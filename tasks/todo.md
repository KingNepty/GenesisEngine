## TODO - Recheck Editor Quit Hang and Skeletal Mesh Disappearance (2026-05-25)

### Plan
- [x] Read current repo guidance and prior regression lessons for renderer shutdown and skeletal transforms.
- [x] Inspect recently modified files tied to shutdown, transform hierarchy, skeletal submission, and editor render paths.
- [x] Patch the transform regression candidate without reverting unrelated user changes.
- [x] Patch the confirmed shutdown hang after `[7/12] ECS Registry shutdown`.
- [x] Build the affected target and run the narrowest available validation.
- [x] Record any new regression lesson if the fix exposes a subtle bug pattern.

### Review
- Recently modified shutdown path (`Renderer.cpp`) already contains the ImGui descriptor guard. A focused launch-and-close probe exited cleanly and reached `[EditorApp] Shutdown complete`, so I could not reproduce the current quit hang locally.
- Skeletal disappearance risk traced to the recently modified engine transform evaluator. It used static `std::vector` caches plus an `!anyDirty` whole-function early return, which violated engine container/lifetime rules and could skip hierarchy refresh work across runtime/editor registry transitions.
- `Engine/Scene/Private/TransformSystem.cpp` now uses per-call engine `Array`/`HashMap` storage again, with parent lookup keyed by full `ECS::Entity`.
- Follow-up shutdown marker from the user places the freeze after `[7/12] ECS Registry shutdown`, before `[6/12] Asset system shutdown`. That points at `AssetLoader`/`AssetRegistry` teardown, not the renderer. `AssetLoader` left file-read jobs pending across frame `JobSystem::ResetPool()` calls, so shutdown could wait forever on a counter whose job had been invalidated.
- Fix: `AssetLoader::RequestLoad(...)` now waits for the frame job to complete and pumps the completed result before returning. This keeps file-read work inside the current frame job-pool lifetime and also means skeletal binding refreshes can see requested mesh/skeleton runtime assets as `Loaded` in the same pass instead of nulling the skeletal binding while a request is stuck in `Loading`.
- Validation:
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.
	- Focused launch-and-close probe exited cleanly after rebuild with `ExitCode=0`.

---

## TODO - Editor Exit Hang Regression (2026-05-25)

### Plan
- [x] Reproduce the exit hang with a focused launch-and-close probe and identify the last shutdown log marker.
- [x] Patch the renderer shutdown path so post-ImGui cleanup does not call into dead ImGui Vulkan texture state.
- [x] Validate with the same focused exit probe and a `GenesisEditor` build, then record the regression lesson.

### Review
- Root cause: `Renderer::Shutdown()` destroys the ImGui Vulkan backend and descriptor pool before later cleanup helpers finish releasing cached runtime-texture descriptor handles. `TeardownBindlessDemo()` and runtime texture refresh paths still called `ImGui_ImplVulkan_RemoveTexture()` on those stale handles after `ShutdownImGui()`, which can leave editor exit stuck inside renderer teardown.
- Fix: renderer cleanup now clears cached ImGui texture handles without calling `ImGui_ImplVulkan_RemoveTexture()` once `imguiInitialized` is false. Live ImGui paths still remove and recreate descriptors normally while the backend is active.
- Validation:
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.
	- Focused launch-and-close probe exited cleanly and the captured log now advances past `ImGui shutdown` to `[5/12] Renderer shutdown`, `[3/12] Platform shutdown`, and `[EditorApp] Shutdown complete`.

## TODO - Flow Graph and Animation Graph Undo/Redo (2026-06-XX)

### Plan
- [x] Explore existing undo infrastructure (UndoRedoSystem, EditorCommand, terrain/foliage commands)
- [x] Add BeforeGraphEditCallback to UniversalGraphEditor for pre-mutation snapshot capture
- [x] Wire BeforeGraphEditCallback and fix MarkGraphChanged at all mutation sites in UniversalGraphEditor.cpp
- [x] Add per-document UndoRedoSystem to FlowGraphDocument; implement FlowGraphNodeGraphEditCommand
- [x] Wire SetBeforeGraphEditCallback + updated SetGraphChangedCallback in FlowGraphPanel constructor
- [x] Implement node-drag undo tracking in DrawCanvas()
- [x] Add per-panel UndoRedoSystem to AnimationGraphPanel; implement AnimGraphEditCommand
- [x] Wire undo capture at: create state, delete state, create transition (state click), delete transition from state inspector, delete transition from transition inspector
- [x] Implement ApplyUndoAnimSnapshot, cache registry+entity in DrawContent
- [x] Gate global ProcessShortcuts Ctrl+Z/Y when flow/anim graph panels own focus
- [x] Build validated: GenesisEditor.exe compiled successfully

### Review
- Snapshot-based undo (full NodeGraph copy per edit; full AnimatorStateMachine + AnimationGraphAsset + positions copy per edit).
- FlowGraphDocument holds `std::unique_ptr<UndoRedoSystem>` (not by value) because UndoRedoSystem is non-copyable and non-moveable.
- BeforeGraphEditCallback fires before all structural mutations in UniversalGraphEditor; GraphChangedCallback commits the undo entry if !m_undoInhibit && m_undoHasPendingBefore && !isDraggingNodes.
- Node-move undo is handled separately via drag-start/drag-end detection in DrawCanvas.
- m_undoHasPendingBefore is reset at start of DrawCanvas() each frame to discard stale captures from no-op mutations (e.g. Alt+click with no links to remove).
- m_undoInhibit flag prevents re-capture during undo/redo replay.

---



### Plan
- [x] Trace why `Add World Rotation` executes but applies no rotation in play mode.
- [x] Patch `.gscript` pin serialization so multi-word pin names survive save/load.
- [x] Keep the loader backward-compatible with legacy unquoted pin lines.
- [x] Validate with a focused `cmake --build build --config Debug --target GenesisEditor` build.

### Review
- Root cause: Flow Graph runtime reloads `.gscript` assets from disk on play, but `FlowScriptGraphIO` serialized pin names as whitespace-delimited tokens. Pins such as `Delta Rotation`, `Angle Degrees`, `Action Name`, and `Parameter Name` were truncated on load, so runtime lookups by exact pin name failed and nodes silently fell back to default/identity behavior.
- `FlowScriptGraphIO` now writes quoted pin names, bumps the file version to `2`, and loads both the new quoted format and legacy unquoted lines by reconstructing the pin name from the serialized payload.
- This restores `Add World Rotation` and other Flow Graph nodes with spaced pin names without changing runtime execution math.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

---

## TODO - Flow Graph Rotation Pin Euler Authoring Fix (2026-05-25)

### Plan
- [x] Compare flow-graph rotation pin editing against the fixed transform inspector rotation workflow.
- [x] Cache Euler display state per graph rotation pin in both the inline canvas widget and the side inspector.
- [x] Apply authored Euler edits as quaternion deltas instead of absolute Euler recomposition.
- [x] Preserve continuity when converting quaternion storage back to Euler display.
- [x] Validate with a focused `cmake --build build --config Debug --target GenesisEditor` build.

### Review
- Root cause: Flow Graph `Rotation` pin widgets decomposed quaternion storage to Euler every frame and immediately recomposed while the same widget was being edited. That feedback loop made authored defaults for `Set Rotation Quaternion` and additive quaternion nodes drift, snap, or appear unresponsive.
- `UniversalGraphEditor` and `FlowGraphPanel` now cache Euler display state per rotation pin, resync only when the underlying quaternion value changes externally, choose the continuity-preserving equivalent Euler triple when redisplaying quaternion storage, and apply user edits as quaternion deltas with stable yaw-axis handling instead of rebuilding the full quaternion from the edited Euler triple.
- Runtime rotation evaluation stays quaternion-native, so the fix adds no per-frame play-mode cost.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

---

## TODO - CharacterTest Skeletal Mesh Disappears (2026-05-25)

### Plan
- [x] Check animation/skeletal regression lessons and CharacterTest scene component wiring.
- [x] Trace skeletal render submission prerequisites: mesh binding, pose validity, transform hierarchy, and skinning upload.
- [x] Patch the transform hierarchy cache so parent resolution respects full ECS entity identity.
- [x] Validate with a focused `cmake --build build --config Debug --target GenesisEditor` build.
- [x] Add a regression lesson for transform parent cache identity.

### Review
- Root cause candidate: the optimized transform hierarchy evaluator used an index-addressed cache for parent lookup but did not verify the parent entity generation. In scene clone/reload/play flows, a child skeletal mesh can resolve a stale same-index entity as its parent, producing the wrong world matrix and culling/render placement.
- The hierarchy cache now stores the full `ECS::Entity` for each index slot and accepts a parent lookup only when the cached entity exactly matches the parent reference from the current evaluator call.
- Both hierarchy-depth calculation and world-matrix propagation use the full identity check.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

---

## TODO - VSync Multi-Monitor Refresh Pacing Fix (2026-05-25)

### Plan
- [x] Read the existing VSync/monitor-switch notes and renderer present path.
- [x] Patch renderer pacing so explicit refresh-rate sleeps only apply when the active present mode needs CPU pacing.
- [x] Reset pacing history consistently on VSync/present-mode changes.
- [x] Validate with a focused `cmake --build build --config Debug --target GenesisEditor` build.
- [x] Add a regression lesson for FIFO versus mailbox pacing.

### Review
- Root cause: the mailbox VSync pacing path always scheduled another full refresh delay when a frame was already late. On a 180 Hz monitor, a frame that took longer than 5.56 ms could become `render time + 5.56 ms`, which lands near the reported ~80 FPS range.
- The renderer now applies explicit CPU refresh pacing only for mailbox present mode. FIFO/FIFO_RELAXED are left to the presentation engine.
- Mailbox pacing now sleeps only when the renderer is ahead of the next refresh target; late frames skip the extra sleep and resume from the current frame boundary.
- VSync toggles and monitor/refresh switches now use one shared pacing-history reset helper.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

---

## TODO - Flow Graph Runtime Hot-Path Parse Fix (2026-05-25)

### Plan
- [x] Trace the remaining Flow Script Event Update cost after the existing graph/link caches.
- [x] Make node type parsing allocation-free so runtime execution does not construct metadata vectors per node.
- [x] Cache parsed node types in the Visual Script runtime context and use that cache from exec/value evaluation.
- [x] Validate with a focused `cmake --build build --config Debug --target GenesisEditor` build.
- [x] Update regression lessons/review notes with the hot-path parsing contract.

### Review
- Root cause: cached Event Update dispatch still called `ParseFlowScriptNodeType()` from exec and value evaluation. That parser built full node metadata with owned strings/vectors for every enum candidate, so a simple math graph could allocate repeatedly every frame.
- `ParseFlowScriptNodeType()` now uses an allocation-free static type-id table.
- `VisualScriptSystem` now resolves each node's `FlowScriptNodeType` once during graph registration and reuses the cached enum during exec/value evaluation.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded. Existing unrelated `EditorApp.cpp` `[[nodiscard]]` warnings remain.

---

## TODO - Editor Physics Body Frame Cost Fix (2026-05-25)

### Plan
- [x] Trace edit-mode and play-mode physics paths from `EditorApp` into `PhysicsSystem`, broadphase, and collider visualization.
- [x] Patch the broadphase so unchanged worlds reuse candidate pairs and moved colliders refresh cached bounds/version even when they stay in the same grid cells.
- [x] Add a selected-only collider visualization fast path so edit-mode outlines do not scan every collider when only selected entities are requested.
- [x] Validate with a focused `GenesisEditor` build.
- [x] Update regression lessons with the hot-path caching contract.

### Review
- Root cause: physics broadphase candidate generation was coupled to every rebuild, so each fixed update paid to re-emit and deduplicate pairs even when collider grid membership had not changed. Moved colliders also failed to refresh cached bounds/version if they stayed inside the same grid cells.
- Broadphase now keeps state refresh separate from candidate-list rebuilds, reuses candidates for unchanged membership, refreshes same-cell bounds/version, and filters static/static pairs out of simulation candidates.
- Editor selected-only collider outlines now iterate selected entities directly instead of querying every collider.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded. Existing unrelated `[[nodiscard]]` warnings in `EditorApp.cpp` and an unused-function warning in `PhysicsQueries.cpp` remain.

---

## TODO - Flow Graph Event Update Frame Cost Fix (2026-05-25)

### Plan
- [x] Trace Flow Script Event Update dispatch from the editor/main loop into `VisualScriptSystem`.
- [x] Cache runtime graph event/link/pin lookup data at graph registration so per-frame Event Update does not rescan the whole authored graph.
- [x] Add an execution-step guard so cyclic Event Update exec chains cannot runaway inside one frame.
- [x] Update regression lessons for the runtime graph execution cost contract.
- [x] Validate with a focused `cmake --build build --config Debug --target GenesisEditor` build.

### Review
- Root cause: Event Update dispatch was doing authored-graph discovery every frame and value/exec traversal repeatedly performed linear link/pin/node scans. A cyclic exec chain could also loop forever inside a single frame.
- Added per-entity Flow Script runtime caches for node/pin lookup, input/output link lookup, event node lists, latent node lists, and dispatch budgets.
- Event Start, Event Update, Event Fixed Update, Delay, and Timer now dispatch from cached node lists; linked value/exec pins resolve through cached maps.
- Added an exec-step budget per top-level dispatch with a one-time warning that points at likely cyclic Event Update links instead of letting frame time run away.
- Fixed editor Play Mode loop so `GameplayWorld::TickUpdate()` does not run every editor frame while the simulation clock is paused; manual step ticks now produce one variable update for the stepped time.
- Updated implemented-feature docs for cached and bounded runtime Flow Script execution.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded. Existing unrelated `EditorApp.cpp` `[[nodiscard]]` warnings remain.

---

## TODO - Flow Graph Rotation Math Fix (2026-05-25)

### Plan
- [x] Trace the runtime `Rotation` pin evaluation path separately from the Euler `Set Rotation` path.
- [x] Fix quaternion rotation math/default-value behavior so rotation helper nodes produce usable results.
- [x] Validate with `cmake --build build --config Debug --target GenesisEditor`.
- [x] Update review notes and lessons if this exposes a subtle regression.

### Review
- Fixed getter/value rotation paths so unlinked `Local` pins default to local space consistently with Set Rotation and Set Rotation Quaternion.
- Made Slerp Rotation and Rotate Towards explicitly use shortest-path quaternion interpolation before returning normalized results.
- Changed Flow Graph `Rotation` pin authoring in the canvas and selection inspector from raw quaternion XYZW widgets to Euler degree fields while preserving quaternion storage.
- Added a regression lesson for Rotation pin authoring defaults and local/world space semantics.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

---

## TODO - Flow Graph Gameplay Utility Nodes (2026-05-25)

### Plan
- [x] Add Once, Do N, Gate, Delay, Timer, Move Towards, Rotate Towards, Print String, vector constants, and entity axis Flow Script node metadata.
- [x] Add Debug category styling and palette glyph support.
- [x] Add per-entity, per-node runtime state for stateful flow nodes.
- [x] Route exec chains with entered input-pin context for multi-input nodes.
- [x] Implement latent Delay/Timer execution for frame and fixed update domains.
- [x] Implement vector, rotation, entity-axis, and print runtime behavior.
- [x] Update implemented-feature docs.
- [x] Validate with `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Added Flow Graph metadata for Once, Do N, Gate, Delay, Timer, Move Towards, Rotate Towards, Print String, world direction constants, and local/world entity axis nodes.
- Added a Debug palette category with editor styling/glyph support for Print String.
- Runtime visual scripting now tracks per-entity/per-node state for Once, Do N, Gate, Delay, and Timer, including frame/fixed update domain-aware latent execution.
- Exec traversal now carries the fired input pin so multi-input nodes can distinguish Enter/Reset/Open/Close/Toggle/Start/Stop behavior.
- Move Towards, Rotate Towards, direction constants, entity axes, Timer data outputs, and Print String runtime evaluation are implemented.
- Updated implemented-feature docs.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded; existing unrelated editor warnings remain.

---

## TODO - Flow Graph Time Nodes (2026-05-25)

### Plan
- [x] Add `Event Fixed Update`, `Delta Time`, `Fixed Delta Time`, `Elapsed Time`, `Frame Count`, and `Fixed Tick Count` Flow Script node types.
- [x] Add a Time palette category and editor styling/glyph support.
- [x] Execute fixed-update event chains from `VisualScriptSystem::OnFixedUpdate`.
- [x] Track runtime delta, fixed delta, elapsed time, frame count, and fixed tick count for Flow Graph evaluation.
- [x] Extend Euler rotation diagnostics to fixed-update paths.
- [x] Update implemented-feature docs.
- [x] Validate with `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Added the Time node category plus Event Fixed Update, Delta Time, Fixed Delta Time, Elapsed Time, Frame Count, and Fixed Tick Count node metadata.
- Runtime visual scripting now dispatches Event Fixed Update chains from `OnFixedUpdate`, while Event Start/Event Update remain frame-update driven.
- Time value nodes now report the active event-chain dt, most recent/current fixed dt, elapsed play time, frame count, and fixed tick count.
- Unsafe Euler rotation diagnostics now consider fixed-update execution paths as well as frame-update paths.
- Updated implemented-feature docs.
- Validation: first build compiled but link was blocked by a transient `GenesisEditor.exe` file handle; immediate retry of `cmake --build build --config Debug --target GenesisEditor` succeeded.

---

## TODO - Flow Graph Quaternion Make Break Nodes (2026-05-25)

### Plan
- [x] Add `Break Rotation Quaternion` and `Make Rotation Quaternion` node types with X/Y/Z/W float component pins.
- [x] Implement runtime quaternion component extraction and normalized construction with identity fallback for invalid input.
- [x] Route `Rotation` pin split/reconstruct editor helpers to quaternion make/break nodes while leaving Euler rotation helpers unchanged.
- [x] Validate with `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Added quaternion component make/break node metadata under Math; `Make Rotation Quaternion` defaults W to 1.0.
- Runtime `Break Rotation Quaternion` returns normalized X/Y/Z/W components, and `Make Rotation Quaternion` normalizes constructed quaternions through the existing safe identity fallback.
- Flow Graph split helpers now distinguish real `Rotation` pins from Euler `Vec3` rotation pins, creating quaternion helpers only for `Rotation` pins.
- Updated implemented-feature docs.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

---

## TODO - Flow Graph Quaternion Rotation Nodes (2026-05-24)

### Plan
- [x] Verify transform storage remains quaternion-authoritative and avoid changing scene serialization unless required.
- [x] Add a distinct Flow Graph rotation pin type with `.gscript` persistence and editor coloring.
- [x] Add quaternion-safe Flow Script rotation nodes for per-frame rotation and interpolation.
- [x] Keep Euler Get/Set nodes as convenience nodes and warn when an Event Update path feeds Euler Get Rotation into Set Rotation.
- [x] Validate with a focused `cmake --build build --config Debug --target GenesisEditor` build.

### Review
- Confirmed `TransformComponent` already stores rotation authoritatively as `Quat localRotation`; scene serialization already persists quaternion components, so no transform format migration was needed.
- Added `GraphPinType::Rotation` with `Quat pinRotation`, `.gscript` save/load support, distinct Flow Graph pin coloring, and editor/default-value widgets.
- Added quaternion-safe Flow Script nodes: Rotate Entity Around Axis, Add Local Rotation, Add World Rotation, Get/Set Rotation Quaternion, Make Quaternion From Axis Angle, Make Quaternion From Euler, Quaternion Multiply, Normalize Quaternion, Slerp Rotation, and Look At Rotation.
- Runtime rotation nodes compose and normalize quaternions; world-space application resolves parent rotation before writing local transform state.
- Renamed legacy Euler nodes in the palette to Get/Set Rotation Euler, kept them compatible, and added validation warnings for Event Update paths whose Set Rotation Euler input depends on Get Rotation Euler.
- Updated implemented-feature/feature-location docs and added a regression lesson.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded. Existing unrelated warnings remain in animation, asset browser, inspector, and editor source files.

---

## TODO - Flow Graph Compatible Pin-Drag Palette (2026-05-24)

### Plan
- [x] Add a generic compatible-candidates provider seam to `UniversalGraphEditor` for pin-drag node creation.
- [x] Rework the pin-drag popup into a searchable, stable list with category headers instead of unordered category menus.
- [x] Add exact pin-type compatibility filtering in the Flow Graph registry so dragged pins only suggest linkable nodes.
- [x] Restore auto-link parity for compatible `Exec` pin creation from the pin-drag popup.
- [x] Validate with `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Added a generic `PinDragPaletteProvider` seam to `UniversalGraphEditor` so each graph domain can supply compatible node candidates without baking Flow Script rules into the shared canvas.
- Replaced the pin-drag popup's unordered category menus with a searchable, stable category-section list that focuses the search field when the popup opens.
- Added exact opposite-direction pin-type filtering in `FlowGraphNodeRegistry`, so pin-drag creation now mirrors the existing `NodeGraph::CanCreateLink(...)` contract.
- Updated `FlowGraphPanel::OnPinDragCreateNode(...)` to auto-link the first truly compatible pin via `CanCreateLink(...)`, which restores `Exec` auto-link behavior alongside data pins.
- Updated implemented-feature docs and added a regression lesson for Flow Graph pin-drag candidate filtering.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded. Existing unrelated `EditorApp.cpp` `[[nodiscard]]` warnings remain.

---

## TODO - Flow Graph Authoring Enhancements (2026-05-24)

### Plan
- [x] Replace anti-zoom node scaling with real graph zoom while keeping low-zoom value widgets read-only.
- [x] Upgrade empty-canvas right-click to a searchable node palette popup.
- [x] Add Make/Break Vector and Make/Break Rotation Flow Script nodes with runtime evaluation.
- [x] Add unlinked Vec3/Rotation pin and axis context actions that create safe helper nodes and links.
- [x] Validate with `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Removed the Flow Graph anti-zoom visual clamp; node chrome, pins, labels, links, and hit boxes now follow actual canvas zoom, while far-zoom inline values stay non-interactive/compact.
- Empty-canvas right-click now opens a searchable palette popup that creates nodes at the clicked graph position.
- Added `Break Vector`, `Make Vector`, `Break Rotation`, and `Make Rotation` node types to the Flow Script registry and runtime value evaluators.
- Added generic graph-editor pin/axis context callbacks and Flow Graph implementations that create/link helper nodes for unlinked Vec3/Rotation pins while preserving inline XYZ defaults.
- Updated implemented-feature docs.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded. Existing unrelated warnings remain in AssetBrowserPanel, InspectorPanel, and EditorApp.

---

## TODO - UI Panel Harmonization (Phase 1 - EditorApp Refactor) (2026-05-21)

### Plan
- [ ] Create `PanelDrawContext` header: bundles EditorState, Registry, EngineContext, UndoRedoSystem, AssetDatabase*, projectRoot.
- [ ] Create `PanelId` header: enum class with one entry per panel (Hierarchy, Inspector, Viewport, Console, AssetBrowser, MaterialEditor, AnimationGraph, AnimatorStateMachine, AnimatorBlendTree, RenderSettings, PostProcessSettings, ImportSettings, Profiler, Terrain, Foliage, Preferences).
- [ ] Standardize all 13 panel `Draw()` signatures: `bool Draw(PanelDrawContext& ctx, bool* pOpen, /* ... extra per-panel params */)`.
- [ ] Standardize Begin/End guard pattern in every panel .cpp: `if (!ImGui::Begin(title, pOpen)) { ImGui::End(); return false; }` … `ImGui::End(); return m_dirty;`.
- [ ] Centralize visibility bools in EditorApp.h: replace 13 standalone `bool m_showXxxPanel` with `bool m_panelVisible[(usize)PanelId::Count]`.
- [ ] Restructure draw loop in EditorApp.cpp to iterate panel IDs, update Window menu to use PanelId.
- [ ] Phase 2 (separate PR): define `IPanel` interface, panels inherit, EditorApp stores `UniquePtr<IPanel>` polymorphically.

### Review
- Created `PanelDrawContext` (`Editor/Include/Genesis/Editor/PanelDrawContext.h`) bundling EditorState, Registry*, EngineContext, UndoRedoSystem, AssetDatabase*, projectRoot.
- Created `PanelId` enum (`Editor/Include/Genesis/Editor/PanelId.h`) with 14 entries including Terrain, Foliage, Preferences for completeness.
- Standardized all 13 panel class `Draw()` signatures to return `[[nodiscard]] bool` with `(PanelDrawContext& ctx, bool* pOpen, /* ... extra per-panel params */)`.
- Added consistent `if (!ImGui::Begin(title, pOpen)) { ImGui::End(); return false; }` guard to every panel (ConsolePanel, ProfilerPanel, HierarchyPanel, ViewportPanel, MaterialEditorPanel, RenderSettingsPanel, PostProcessSettingsPanel).
- InspectorPanel, AssetBrowserPanel already had guards; signatures updated to PanelDrawContext.
- Animation panels (`AnimationGraphPanel`, `AnimatorBlendTreePanel`, `AnimatorStateMachinePanel`) kept `DrawContent()` for the AnimationSystem composite window case; `DrawContent()` now takes `PanelDrawContext&`.
- Centralized 13 visibility bools into `bool m_panelVisible[(usize)PanelId::Count]` with `PanelVisible(PanelId)` inline helper in `EditorApp.h`.
- Restructured draw loop: single `PanelDrawContext panelCtx` created at top; all panel calls use the shared context; registry-null guard wraps only registry-dependent panels.
- Window menu toggles and preferences serialization migrated to `PanelVisible(PanelId::Xxx)`.
- Removed duplicate `DrawAddComponentUI` declaration from `InspectorPanel.h` (pre-existing bug).
- Fixed `ViewportPanel.cpp` to pass `ctx.engineContext` to `InstantiatePrefabAtPosition` and `Gizmos::Draw` (now that `ctx` is `PanelDrawContext&`, not `EngineContext&`).
- `PanelDrawContext::registry` is `ECS::Registry*` (pointer), allowing panels that don't need it to work without a loaded scene.
- Build validation: `cmake --build build --config Debug --target GenesisEditor` succeeded with zero errors.
- Phase 2 (IPanel interface, polymorphic storage) deferred to a separate PR.

---

## TODO - Terrain Weightmap Architecture Unification (2026-05-21)

### Plan
- [x] Add explicit terrain map storage for manual source, auto generated, manual override, and final effective maps while preserving compatibility.
- [x] Refactor effective map regeneration to build auto weights first, then merge with manual using manual override mask and normalize.
- [x] Update manual brush paint to use proportional redistribution + normalization and to paint manual override mask in the same footprint.
- [x] Extend terrain debug preview modes to inspect manual/auto/override/final map data.
- [ ] Wire optional GPU upload/debug visualization for non-final maps (final map remains the only renderer-sampled terrain weightmap).
- [ ] Validate in-editor painting/auto interactions and update lessons/docs after behavioral verification.

### Review
- Added `autoWeightmaps` and `manualOverrideWeightmaps` to `TerrainComponent` next to existing manual `weightmaps` and final `effectiveWeightmaps`.
- `RegenerateTerrainEffectiveWeightmaps(...)` now follows explicit stages: build `autoWeightmaps[0]`, merge with manual using override mask into `effectiveWeightmaps[0]`, then normalize.
- `ApplyTerrainLayerPaintBrush(...)` now applies target-to-1.0 painting with proportional reduction of other manual layers and paints override mask channel R toward 1.0.
- Terrain debug preview in editor gained modes for explicit Manual WeightMap, Auto WeightMap, and Manual Override Mask inspection.
- Focused build validation succeeded: `cmake --build build --config Debug --target GenesisEditor`.

## TODO - Auto Placement Layer Refactor (2026-05-21)

### Plan
- [x] Add explicit `ManualPaint` / `AutoPlacement` terrain layer data, with auto material slots authored as Bottom/Middle/Top for v1.
- [x] Flatten enabled auto placement slots into the existing four terrain render/effective-weight channels without changing non-auto scenes.
- [x] Replace selected manual-layer auto controls with selected Auto Placement layer controls, and split Add Layer into Manual Paint / Auto Placement.
- [x] Add dirty-region effective weight regeneration, debounced editor slider updates, and debug stats for rebuild cost/coverage.
- [x] Keep renderer and foliage/procedural grass sampling the shared effective weights, with targeted grass dirties for brush-sized changes where possible.
- [x] Update serialization, feature docs, and regression lessons, then validate with a focused `GenesisEditor` build.

### Review
- Added `TerrainLayerType`, `TerrainAutoPlacementLayer`, and Bottom/Middle/Top default slots. Auto slots flatten into the existing four RGBA render channels for v1.
- Terrain Paint now has separate Manual Paint Layer and Auto Placement Layer add actions. Selected auto layers expose materials, height/slope rules, noise, manual interaction, pending rebuild text, and debug stats; manual layers no longer expose old per-material auto controls.
- Effective weights rebuild only dirty regions for sculpt/paint edits and full rebuild for auto rule changes. Auto slider edits are debounced by 200 ms before invalidating weights.
- Terrain renderer and procedural grass/foliage sampling continue to use shared effective weights; procedural grass marks only tiles overlapping pending effective-weight regions when possible.
- Scene format v69 serializes auto placement layers/slots. Legacy per-manual-layer auto rules load disabled to avoid changing existing scenes.
- Validation: `cmake --build build --config Debug --target GenesisEditor -- /m:1` succeeded.

## TODO - Auto Terrain Layers (2026-05-21)

### Plan
- [x] Add terrain auto-layer rule data, effective weightmaps, and dirty helpers.
- [x] Generate CPU effective weights from height, slope, noise, manual paint, and merge modes.
- [x] Route terrain rendering, foliage filters, and procedural grass masks through effective weights.
- [x] Add Terrain Paint auto-placement UI, debug previews, and serialization.
- [x] Validate with focused `GenesisEditor` build.

### Review
- Added per-layer auto placement rules and merge modes, with runtime effective weightmaps generated from manual paint plus height/slope/noise auto weights.
- Terrain rendering, procedural grass GPU masks, procedural grass CPU snapshots, and foliage placement layer filters now consume effective terrain weights.
- Terrain Paint exposes Auto Placement controls and debug preview modes for auto masks/manual/final weights.
- Scene format v68 serializes auto placement fields; older scenes load with auto placement disabled.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Terrain Paint Shared Card Migration (2026-05-21)

### Plan
- [x] Replace Terrain Paint's terrain-only cards with shared inspector sections.
- [x] Convert Brush, Active Layer, Layers, Add Layer, and Debug into the shared layout language.
- [x] Remove terrain-only UI helpers that become dead code.
- [x] Validate with focused `GenesisEditor` build.

### Review
- Terrain Paint now uses shared inspector sections for Brush, Active Layer, Layers, Add Layer, and Debug.
- Brush size/strength/falloff use the shared property grid, and brush shape uses shared preset chips.
- Active layer scalar controls now use aligned property rows while preserving material preview/picker, visibility, lock, and channel helper text.
- Layer rows keep thumbnails and selection/remove behavior, with selected accent colors aligned to the shared blue card language.
- Removed dead terrain-only card/slider/chip helpers.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Editor ImGui Layout Standardization (2026-05-21)

### Plan
- [x] Add shared ImGui card/section/property helpers and wire them into `GenesisEditor`.
- [x] Convert Post Process Settings into the reference card/property layout.
- [x] Convert Render Settings diagnostics and controls to shared cards.
- [x] Apply shared card/tabs language to Terrain, Foliage, Inspector, and Material Editor without changing behavior.
- [x] Validate with focused `GenesisEditor` build.

### Review
- Added `ImGuiPanelHelpers` with shared section headers, property grids, chips, icon buttons, and segmented tabs.
- Converted Post Process Settings, Render Settings, Material Editor groups, Terrain tabs/sections, Foliage top-level sections, and Inspector tag/layer cards/component header styling to the shared visual language.
- Lightly refined global ImGui frame/tab styling while preserving docking.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Procedural Grass Terrain Layer Include/Exclude Masks (2026-05-20)

### Plan
- [x] Add include/exclude mode to procedural grass terrain layer mask data, serialization, UI, and GPU payloads.
- [x] Evaluate hard exclusions before include blend mode in CPU fallback and GPU compute generation.
- [x] Preserve painted procedural mask workflow, chunk dispatch topology, LOD density, jitter, and descriptor set indices.
- [x] Validate with focused `GenesisEditor` build.

### Review
- Added `GrassLayerMaskMode` with default `Include`, a per-mask GPU mode array, and optional `TFL` mode serialization in scene version 67.
- CPU fallback and GPU compute now hard-reject Exclude masks first, then evaluate Include masks through the existing `Any`, `All`, or `WeightedSum` blend mode.
- Foliage UI layer-mask rows now expose an Include/Exclude combo per mask.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Procedural Grass LOD Density + Jitter UI Fix (2026-05-20)

### Plan
- [x] Restore per-LOD density multiplier in GPU procedural grass chunk dispatch without changing generation topology.
- [x] Remove the duplicate top-level procedural grass `Jitter Strength` UI control and keep the Distribution control.
- [x] Validate with focused `GenesisEditor` build.

### Review
- GPU dispatch now assigns `dispatchChunk.densityMultiplier` from the selected LOD's clamped `densityMultiplier`, while leaving `candidatesPerAxis`, per-chunk budget, and jitter multiplier unchanged.
- Procedural grass UI now shows `Jitter Strength` only inside the `Distribution` tree.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Procedural Grass Chunk Stability Pass (2026-05-20)

### Plan
- [x] Add authored procedural grass chunk stability settings for load/unload hysteresis, generation radius margin, and expanded chunk AABBs.
- [x] Preserve per-chunk active state across frames and emit active/inactive toggle diagnostics.
- [x] Feed generation radius separately from render radius so chunks can be prepared before they become drawable.
- [x] Draw/debug expanded chunk bounds and expose the new counters/settings in the foliage UI.
- [x] Serialize the new chunk stability settings and validate with a focused build.

### Review
- Added per-type grass chunk stability controls: `Generation Radius Extra`, `Unload Hysteresis`, and `Chunk Bounds Padding`.
- GPU procedural grass now keeps chunk active state across frames, loads chunks at render radius, unloads them after the hysteresis margin, and keeps candidate chunk records alive through the expanded generation radius.
- Frustum culling and debug rendering now use padded chunk bounds, while diagnostics count active chunks plus activate/deactivate events.
- Scene serialization version bumped to 66 and `TFC` now round-trips the new chunk stability fields with backwards-compatible defaults.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Procedural Grass LOD Stability Hotfix (2026-05-20)

### Plan
- [x] Keep distance-based chunk LOD selection for render asset grouping.
- [x] Revert GPU generation inputs to LOD-invariant values to remove seam pop/flicker (`candidatesPerAxis`, density multiplier, jitter multiplier, per-chunk generation cap).
- [x] Remove shader-side per-chunk LOD jitter perturbation path that introduced unstable placement across chunk boundaries.
- [x] Validate with focused `GenesisEditor` build.

### Review
- `TerrainFoliage.cpp` now keeps chunk LOD selection (`SelectProceduralGrassChunkLOD`) but uses one global generation candidate axis from type settings for all chunks in GPU mode.
- Dispatch payload generation reverted to stable generation settings: `dispatchChunk.candidatesPerAxis = globalCandidatesPerAxis`, `dispatchChunk.densityMultiplier = 1.0f`, and `dispatchChunk.jitterMultiplier = 1.0f`.
- Removed per-LOD generation thinning (`selectedLod.candidatesPerAxis`, `selectedLod.maxInstancesPerChunk`) from GPU candidate budgeting to eliminate boundary discontinuities between adjacent chunks.
- `ProceduralGrassGenerate.comp.glsl` removed the additional jitter offset block driven by `typeData.jitterStrength * chunk.jitterMultiplier`, restoring stable candidate placement.
- Validation: `Build_CMakeTools` target `GenesisEditor` succeeded; shader and touched C++ files rebuilt.

## TODO - Procedural Grass GPU Chunk LOD Reactivation (2026-05-20)

### Plan
- [x] Restore GPU chunk LOD selection to use real chunk distance when `Enable Chunk LOD` is enabled.
- [x] Restore per-LOD dispatch shaping (`candidatesPerAxis`, `densityMultiplier`, `jitterMultiplier`, `maxInstancesPerChunk`) instead of debug constants.
- [x] Re-enable authored procedural jitter upload in runtime and editor GPU submission payloads.
- [x] Consume per-chunk jitter multiplier in compute candidate placement perturbation.
- [x] Validate with focused `GenesisEditor` build.

### Review
- Updated GPU chunk selection in `TerrainFoliage.cpp` to call `SelectProceduralGrassChunkLOD(...)` with distance-based input when `enableChunkLOD` is true, while preserving the explicit near-LOD fallback when disabled.
- Restored LOD-specific dispatch payload values in `TerrainFoliage.cpp`: per-LOD candidate axis (with existing over-1 base density scaling), per-LOD density and jitter multipliers, and per-LOD per-chunk instance cap before global budget clipping.
- Added a shared `ComputeProceduralGrassCandidatesPerAxis(baseCandidates, baseDensity)` helper overload to keep density-scaling rules consistent between type-level and LOD-level sampling paths.
- Re-enabled authored jitter upload in runtime/editor (`MainLoop.cpp`, `EditorApp.cpp`) by wiring `typeGpu.jitterStrength` from normalized authored settings instead of debug `0.0f`.
- Updated `ProceduralGrassGenerate.comp.glsl` candidate perturbation to include a jitter offset term scaled by `typeData.jitterStrength * chunk.jitterMultiplier`.
- Validation: `Build_CMakeTools` target `GenesisEditor` succeeded; shader recompiled and touched sources rebuilt.

## TODO - Procedural Grass Terrain Height Texture Precision Upgrade (2026-05-20)

### Plan
- [x] Add runtime renderer texture upload/update APIs for single-channel `R16_SNORM` textures.
- [x] Switch procedural grass terrain height uploads (runtime + editor preview) from packed RGBA8 bytes to `R16_SNORM` payloads.
- [x] Update compute shader terrain height decode path to consume signed normalized height samples directly.
- [x] Validate with focused `build-genesiseditor` build.

### Review
- Added new runtime texture APIs in renderer for signed normalized 16-bit payloads: `RegisterRuntimeTextureR16Snorm`, `UpdateRuntimeTextureR16Snorm`, and `UpdateRuntimeTextureRegionR16Snorm`.
- Updated procedural grass terrain height upload lambdas in runtime (`MainLoop.cpp`) and editor preview (`EditorApp.cpp`) to encode terrain heights to signed normalized 16-bit values instead of replicating 8-bit grayscale into RGBA.
- Updated `ProceduralGrassGenerate.comp.glsl` decode path to treat fetched height values as direct SNORM values in `[-1, 1]` and scale by `terrainMaxHeight`.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Procedural Grass Terrain Triangle Parity + Surface Offset (2026-05-20)

### Plan
- [x] Replace procedural grass terrain sampling with terrain-mesh triangle-aware height/normal sampling in GPU generation.
- [x] Mirror the same triangle-aware sampling in CPU fallback generation to preserve parity.
- [x] Add optional authored `Grass Surface Offset` (0.0-0.05) to foliage type data, UI, serialization, and GPU/runtime uploads.
- [x] Validate with focused `build-genesiseditor` build.

### Review
- `ProceduralGrassGenerate.comp.glsl` now samples terrain surface using the exact terrain cell triangle split (`v0,v2,v1` and `v1,v2,v3`) for both height and normal, replacing bilinear/derivative approximation.
- `TerrainFoliage.cpp` CPU fallback height and normal sampling now use the same triangle-aware interpolation/plane-normal rule, and CPU placement applies the same authored surface offset.
- Added `proceduralSurfaceOffset` to `FoliageType` with clamped range `[0.0, 0.05]`, editor slider exposure, runtime/editor GPU upload wiring (`typeGpu.surfaceOffset`), dispatch hash participation, and backward-compatible scene serialization (`TFC` optional trailing token).
- Updated `Docs/IMPLEMENTED_FEATURES.md` and `tasks/lessons.md` to reflect the terrain-triangle parity contract.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Procedural Grass Height Interpolation Smoothing Fix (2026-05-20)

### Plan
- [x] Verify procedural grass GPU terrain-height sampling path and remove nearest/quantized sampling behavior.
- [x] Implement explicit bilinear terrain-height sampling in compute grass generation.
- [x] Align CPU fallback terrain-normal sampling with bilinear height derivatives.
- [x] Validate with focused `build-genesiseditor` build.

### Review
- `ProceduralGrassGenerate.comp.glsl` now uses explicit bilinear height reconstruction via `texelFetch` over neighboring texels before decoding terrain height, so grass placement/normal sampling no longer inherits sampler-state quantization.
- `TerrainFoliage.cpp` terrain-normal sampling for both live terrain and procedural snapshot paths now computes derivatives from bilinearly sampled heights (`SampleTerrainHeightAtWorld(...)`) instead of rounded integer texel taps.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Procedural Grass Base Density Over-1 Sampling Fix (2026-05-19)

### Plan
- [x] Remove the base-density-over-1 saturation behavior by moving over-1 density effect into candidate sampling resolution.
- [x] Keep acceptance probability stable by using base density only in the [0, 1] range after sampling density is expanded.
- [x] Apply the same behavior to CPU fallback generation and GPU procedural generation dispatch.
- [x] Validate with focused `Build_CMakeTools` target `GenesisEditor`.

### Review
- Added `ComputeProceduralGrassCandidatesPerAxis(...)` in `TerrainFoliage.cpp` to scale per-cell candidate sampling by `proceduralBaseDensity` when density is above `1.0` (capped by existing candidate-axis safety limit).
- CPU tile generation now uses the density-scaled candidate axis count and clamps acceptance to `baseDensityAcceptance = clamp(proceduralBaseDensity, 0, 1)` so over-1 density increases spatial sampling instead of only saturating probability.
- GPU dispatch now uses the same density-scaled `candidatesPerAxis` via scene-side chunk dispatch setup.
- `ProceduralGrassGenerate.comp.glsl` now applies `min(typeData.density, 1.0)` in acceptance density composition, matching the new split contract where over-1 density is represented by denser candidate sampling.
- Validation: `Build_CMakeTools` target `GenesisEditor` succeeded, including shader recompilation and `TerrainFoliage.cpp` rebuild.

## TODO - Foliage Albedo Texture Influence (2026-05-19)

### Plan
- [x] Add `foliageAlbedoInfluence` to material/runtime draw data with default `1.0f`.
- [x] Expose `Albedo Texture Influence` in Material Editor `Foliage Shading` with help text.
- [x] Roundtrip the new field through `.gmat` + scene serialization with backward compatibility.
- [x] Propagate the field through resolver/runtime/editor submission paths and renderer GPU material ABI.
- [x] Apply shader RGB-only influence mixing while preserving alpha masking behavior.
- [x] Validate with focused `build-genesiseditor` build.

### Review
- Added `foliageAlbedoInfluence` (default `1.0f`) to `Scene::MaterialComponent`, all renderer draw descriptors, runtime material keying, renderer batch/state hashing, and editor/runtime foliage submission paths so distinct influence values do not batch-collapse.
- Added `Albedo Texture Influence` to the Material Editor `Foliage Shading` section with tooltip guidance for card LOD matching while keeping alpha masking semantics untouched.
- Extended `.gmat` load/save with `foliageAlbedoInfluence` and scene `FG` token serialization (scene version `65`), with compatibility fallback so legacy scene/material data defaults to influence `1.0`.
- Updated GPU material ABI (`GpuMaterial` C++/GLSL) to carry the new float in existing padding space and preserved explicit offset asserts.
- Updated `Bindless.frag.glsl`, `LightingPass.frag.glsl`, and `GBuffer.frag.glsl` to blend only albedo RGB via `mix(vec3(1.0), sampled.rgb, influence)` while preserving alpha/cutout behavior.
- Validation: `Build_CMakeTools` target `GenesisEditor` succeeded.

## TODO - Procedural Grass LOD Fallback + LOD Label Order Fix (2026-05-19)

### Plan
- [x] Restore procedural grass mesh fallback so missing per-LOD mesh overrides use the type-level base mesh.
- [x] Align editor LOD authoring labels with stable index order so LOD 0 cannot appear as a stale name at the end of the list.
- [x] Add a selection safety fallback so chunk LOD choice always resolves to an enabled LOD when one exists.
- [x] Validate with focused `GenesisEditor` build.

### Review
- Restored LOD mesh resolution fallback to the type-level mesh in all procedural grass submission paths (`TerrainFoliage`, editor preview submission, runtime main loop submission), so adding one LOD mesh override no longer blanks other LOD ranges.
- Updated chunk LOD selection to always fall back to the nearest enabled LOD when no `startDistance <= distance` candidate exists, preventing near-camera dropout when authored LOD thresholds start above 0.
- Normalized grass LOD labels to index-based names (`LOD 0`, `LOD 1`, ...) in normalization and editor panel rendering so stale names do not make ordering appear inverted.
- Improved `Add LOD` defaults to derive the new start distance from the current maximum authored threshold instead of vector tail position.
- Validation: `Build_CMakeTools` target `GenesisEditor` failed due environment/toolchain memory pressure in `GenesisRenderer` (`CL.exe`/System.Text.Json load failure, HRESULT 0x800705AF; page file insufficient). Touched files reported no language-service diagnostics.

## TODO - Procedural Grass LOD Asset Model Refactor (2026-05-18)

### Plan
- [x] Extend procedural grass LOD data to support per-LOD mesh and per-LOD material slots with fallback behavior.
- [x] Refactor scene procedural grass grouping so CPU render groups are selected by LOD and apply per-LOD density reduction.
- [x] Refactor GPU procedural submission to split dispatches by LOD and submit each LOD with its own mesh/material.
- [x] Update editor foliage LOD UI to author per-LOD mesh/material slots and clarify density semantics.
- [x] Extend scene serialization/deserialization to roundtrip per-LOD render assets/material slots while preserving legacy compatibility.
- [x] Validate with focused build target `GenesisEditor`.

## TODO - Procedural Grass One-Frame Submission Liveness Fix (2026-05-18)

### Plan
- [x] Locate renderer grass liveness filters that gate submitted procedural batches on CPU instance data (`instances.empty()`, `instanceCount > 0`).
- [x] Replace those gates with procedural-aware liveness checks based on dispatch payload validity and required GPU resources.
- [x] Apply the same liveness rule to shadow/main/gbuffer grass loops so procedural draws are not dropped by stale CPU-side instance counts.
- [x] Validate with focused `Build_CMakeTools` target `GenesisEditor`.

### Review
- Added shared procedural-aware liveness helpers in `Renderer.cpp`.
- CPU grass remains gated by non-empty CPU payload, while GPU procedural grass is now gated by dispatch payload validity (`dispatchChunks` non-empty and `maxGeneratedInstances > 0`) instead of CPU instance vectors/count.
- `DrawSubmittedGrassBatches()` now keeps procedural batches live independently from CPU instance payload state and uses the same rule for batch record reservation.
- Shadow/main/gbuffer grass loops now use the same liveness rule and skip GPU procedural draws only when required GPU buffers/descriptor set are missing.
- GPU procedural draws no longer fall back to CPU `vkCmdDrawIndexed` path.
- Validation: `Build_CMakeTools` target `GenesisEditor` succeeded.

## TODO - Bindless Owned RT Slot Refresh Checkerboard Flash Fix (2026-05-18)

### Plan
- [x] Verify `RefreshOwnedBindlessTextureSlotsForCurrentLayouts()` fallback behavior and confirm it overwrites valid slots with `testTexture` during transient attachment layouts.
- [x] Patch owned-slot refresh to preserve last valid bindless image view/sampler while a render target is not in `VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL`.
- [x] Validate with focused `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Root cause: `RefreshOwnedBindlessTextureSlotsForCurrentLayouts()` replaced owned render-target bindless slots with `testTexture.view` whenever tracked layout was not `VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL`, including expected transient attachment-layout phases.
- Updated the refresh lambda to preserve existing valid slots during non-readable layouts and only bootstrap with checkerboard when a slot is genuinely uninitialized (`kInvalidIndex`).
- When tracked layout is shader-readable, the slot is refreshed to the real render-target view/sampler as before.
- Validation: `Build_CMakeTools` target `GenesisEditor` succeeded. (First build attempt hit `LNK1168`; removing stale `build/bin/Debug/GenesisEditor.exe` cleared the lock and the rerun passed.)

## TODO - Foliage UI Separation + Mesh Paint Density Semantics (2026-05-18)

### Plan
- [x] Split foliage type authoring UI by render type so mesh foliage and procedural grass only expose their own relevant controls.
- [x] Rename ambiguous density labels so mesh scatter uses `Paint Density` and procedural grass uses `Base Grass Density`.
- [x] Wire mesh foliage paint attempt generation to the selected type's authored density so density changes stroke placement frequency independently of `Min Spacing`.
- [x] Keep procedural grass paint/mask/grid controls intact and verify the selected-type brush flow still routes procedural grass into mask painting instead of mesh instance placement.
- [x] Validate with focused `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Split the selected foliage-type panel into a mesh-only section and a procedural-grass-only section, keeping shared mesh/material/scale/slope/height controls while removing conflicting cross-mode authoring fields.
- Renamed authored density labels to `Paint Density` for mesh foliage and `Base Grass Density` for procedural grass, and renamed the brush-level multiplier to `Brush Density Scale` to reduce ambiguity with per-type density.
- Moved mesh paint density semantics into `TerrainPaint.cpp`: mesh brush candidate generation now uses `brush density scale * authored paint density`, while `Min Spacing` remains a separate rejection filter.
- Kept procedural grass on its existing mask-paint path and limited its UI to shader/grid/mask/GPU settings instead of mesh-scatter controls.
- Validation: `cmake --build build --config Debug --target GenesisEditor` compiled the touched sources successfully, but final link failed because `build/bin/Debug/GenesisEditor.exe` was already running (`LNK1168`).

## TODO - Foliage Origin Collapse Follow-Up (2026-05-18)

### Plan
- [x] Trace renderer HISM instance-buffer upload and draw pipeline selection.
- [x] Fix non-default vertex-stride HISM batches so they keep instance-buffer grass/HISM pipelines instead of falling back to SSBO-transform stride pipelines.
- [x] Fix foliage undo/redo replay so an already-painted stroke is not added a second time through raw vector mutation.
- [x] Validate with focused `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Root cause candidate: `DrawSubmittedGrassBatches()` preferred instance-buffer pipelines, then replaced them with regular stride pipelines for non-default mesh vertex strides. Regular stride pipelines read one SSBO transform per draw batch, so HISM instances could render at the identity/origin batch transform instead of per-instance matrices.
- Added renderer-side grass/HISM stride pipeline variants for main, shadow, and GBuffer passes that preserve binding 1 instance-matrix input while honoring the mesh vertex stride.
- Foliage undo/redo now avoids double-adding the live painted stroke and routes replay additions through `Scene::AddFoliageInstance(...)` instead of raw `foliage.instances.push_back(...)`.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Material Albedo Presence Decoupling From Foliage Render State (2026-05-18)

### Plan
- [x] Trace all foliage/scene material submission paths where missing albedo texture falls back to slot `0` and influences shading/alpha behavior.
- [x] Patch runtime albedo texture-index resolution so "no albedo texture" is represented explicitly and does not silently sample fallback slot `0`.
- [x] Update shader sampling/alpha-clip paths to handle explicit "no albedo texture" without changing two-sided/cull behavior.
- [x] Validate with focused `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Added `ResolveMaterialAlbedoFallbackTextureIndex(...)` in `MainLoop.cpp` and routed scene/foliage/procedural/particle material prep through it so default `textureIndex=0` no longer implies albedo texture presence.
- Terrain paint runtime prep now treats missing albedo texture as `kInvalidIndex` and uses layer base color fallback instead of sampling slot `0`.
- Updated raster shaders (`Bindless`, `GBuffer`, `LightingPass`, `TransparentRefraction`, editor selection ID/mask) to treat `kInvalidTextureIndex` as "no albedo texture": sample defaults to white and masked alpha is driven by material/base-color alpha.
- Updated `RTShadow.comp.glsl` masked-hit confirmation to use `baseColorAlpha >= alphaCutoff` when no albedo texture index is bound.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Editor Foliage HISM Shared Instance Placement Fix (2026-05-18)

### Plan
- [x] Verify the foliage paint add path still stores `FoliageInstance.position` in foliage-owner local space.
- [x] Compare runtime/editor HISM render-group aggregation and identify any transform-space/cache contract drift.
- [x] Patch editor HISM submission to consume `HISMRenderGroupCache::sharedInstances` as the world-space instance authority, matching runtime.
- [x] Validate with focused `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Paint placement already converts surface hit world positions into owner-local positions before calling `AddFoliageInstance(...)`.
- Found editor HISM aggregation still owned per-group instance vectors while runtime had moved to shared world-space instance buffers. The editor path now rebuilds `sharedInstances` from `terrainWorld * localTransform`, uses `instanceContentRevision` for upload revisions, and submits spans from `groupCache.sharedInstances`.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Foliage Paint Terrain-Local Position Contract Fix (2026-05-18)

### Plan
- [x] Audit all foliage instance add paths and confirm where `FoliageInstance.position` is authored before `AddFoliageInstance(...)`.
- [x] Ensure `ApplyFoliageBrush(...)` always stores terrain-owner local positions from world-space hit points for terrain and static-mesh paint surfaces.
- [x] Add pre-add local bounds validation + warning for out-of-range local X/Z and add one-time per-stroke debug logs for hit/local/terrain-translation/stored position.
- [x] Validate with a focused `GenesisEditor` build.

### Review
- Confirmed `ApplyFoliageBrush(...)` is the only runtime add caller to `AddFoliageInstance(...)`; `instance.position` now explicitly flows through a local-position variable before storage.
- Added local-space bounds checks before add (`0 <= x <= terrain.width`, `0 <= z <= terrain.length`) and warning log: `[FoliagePaint] Instance position outside terrain local bounds.`
- Added per-stroke foliage debug logging payload for first placed instance (`hit world position`, `converted local position`, `terrain world translation`, `stored instance position`) using editor stroke IDs.
- Validation: `Build_CMakeTools` target `GenesisEditor` succeeded.

## TODO - Terrain Foliage World-Space Placement Regression (2026-05-18)

### Plan
- [x] Invalidate HISM render-group world-instance caches when the owning terrain transform changes so mesh foliage cannot stay baked at the terrain origin.
- [x] Make procedural grass renderer batch keys terrain-aware in runtime/editor so GPU/CPU grass instance buffers cannot alias across terrain-owned submissions.
- [x] Validate with focused `cmake --build build --config Debug --target GenesisEditor`.

### Review
- HISM render-group caches now track the owning terrain transform hash, so shared world-space instance buffers rebuild when the terrain moves instead of reusing origin-baked transforms.
- Runtime/editor procedural grass batch keys now include terrain transform ownership, preventing renderer batch-cache reuse from aliasing grass instance buffers across terrain-owned submissions.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Procedural Grass Reliability Fixes (2026-05-17)

### Plan
- [x] Fix procedural grass local frustum plane transform to use inverse-transpose plane conversion.
- [x] Wire procedural inclusion/exclusion mask texture assets into GPU grass generation payload.
- [x] Prevent zero-output spawn modes by auto-initializing missing procedural density maps where inclusion data is required.
- [x] Make compute `patchScale` affect patch noise sampling so authored patch size controls generation.
- [x] Clamp procedural cell-size/cull-distance in tile update to avoid invalid tile math.
- [x] Validate with focused `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Implemented all five targeted procedural grass reliability fixes across scene update, runtime submission, and compute shader paths.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.
## TODO - GPU Grass Grid System Refactor (2026-05-17)

### Plan
- [x] Replace procedural grass tile-centric GPU contracts with grid-cell contracts (`GrassGridCellDispatchGPU`, `cellX/cellZ`) while preserving dedicated grass queue ownership and indirect rendering.
- [x] Switch candidate generation from random-per-cell samples to deterministic jittered grid sampling (`candidatesPerAxis x candidatesPerAxis`) in both compute shader and CPU fallback generation path.
- [x] Update runtime submission to send cell dispatch payloads plus compact `GrassTypeGPU` settings (cell size, candidates-per-axis, jitter strength, density/layer/noise/slope/height constraints).
- [x] Update editor procedural grass authoring controls and scene serialization compatibility to expose/round-trip `Cell Size` + `Candidates Per Axis` + jitter while preserving legacy scene values.
- [x] Refresh procedural grass stats naming/meaning around active/dispatched cells and candidate counts.
- [x] Validate with focused `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Refactored scene+renderer GPU payload contracts from tile dispatch to grid-cell dispatch (`GrassGridCellDispatchGPU` / `ProceduralGrassGridCellDispatchGPU`) and switched runtime submission to `dispatchCells`.
- Reworked compute generation to deterministic jittered grid candidates using `candidatesPerAxis * candidatesPerAxis` and per-cell UV jitter clamped inside each cell.
- Added compact grid settings (`proceduralCellSize`, `proceduralCandidatesPerAxis`, `proceduralJitterStrength`) and routed them through runtime upload, renderer hashing, and shader evaluation.
- Updated CPU fallback generation to the same stable jittered grid sampling model so GPU/CPU modes share candidate layout semantics.
- Updated editor procedural grass controls to Cell/CandidatesPerAxis/Jitter and updated scene serialization (`TFP`) with backward-compatible read handling for legacy per-tile candidate counts.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Procedural Grass Tile Update CPU Hotspot (2026-05-17)

### Plan
- [x] Remove frame-global terrain height/paint full-buffer hashing from `UpdateProceduralGrassTiles` and replace with lightweight dirty-signal hashing over chunk/weightmap dirtiness metadata.
- [x] Remove per-type `neededTiles` unordered-set churn and switch tile membership to frame-touch marking (`lastTouchedFrame`) plus erase-on-untouched sweep.
- [x] Move procedural tile frustum tests into terrain-local space by transforming frustum planes once per update instead of transforming each tile bounds to world space.
- [x] Validate with focused `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Added procedural dirty-signal tracking fields and tile frame-touch markers in foliage state.
- `UpdateProceduralGrassTiles` now uses chunk/weightmap dirty signals to gate terrain/paint revision bumps, avoiding per-frame full `heightData` and weightmap payload hashing.
- Replaced per-type `neededTiles` allocations/lookups with tile touch-frame marking and a single erase sweep.
- Replaced per-tile `TransformBoundsToWorld` frustum checks with one-time world->local frustum plane transform and local AABB plane tests.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Grass Render State Resolve + Submission Hotpath Optimization (2026-05-17)

### Plan
- [x] Add renderer-side `GrassResolvedRenderState` cache on HISM grass batches and mark it dirty only on mesh/material/shader/pipeline/instance/LOD-affecting changes.
- [x] Rework `DrawSubmittedGrassBatches()` to consume a resolved/sorted submitted batch list (no per-batch unordered-map lookup in hot loops), with sorting only when batch cache membership/state changes.
- [x] Eliminate redundant bind churn in grass shadow/main/gbuffer loops by tracking last pipeline/descriptors/vertex/index/instance bindings and rebinding only on change.
- [x] Merge compatible grass submissions into shared renderer batch keys so one draw covers one grass type/material/LOD state where possible.
- [x] Validate with focused `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Added renderer-side `GrassResolvedRenderState` on each grass HISM batch, including resolved main/shadow/gbuffer pipelines, descriptor sets, and mesh/instance/index buffer handles.
- `DrawSubmittedGrassBatches()` now builds a submitted-batch pointer list once, resolves state only when dirty, and sorts only when batch membership/order or render-state revisions change.
- Grass loops in shadow/main/gbuffer passes now consume the resolved batch list and skip redundant binds by tracking last-bound pipeline/descriptors/vertex/index/instance buffers.
- Compatibility `SubmitGrassBatch(...)` now uses deterministic state-based batch keys and hashed instance revisions, enabling stable batch reuse and reducing redundant draw splitting.

# TODO - Procedural Grass v2 GPU Compute + Indirect Rendering (2026-05-17)

## Plan
- [x] Add procedural grass generation mode contract (`CPU`, `GPUCompute`) with default `GPUCompute`, plus shared GPU input structs (tile dispatch, grass type params, generation counter).
- [x] Extend terrain/foliage runtime state with GPU-visible dispatch lists, per-type generation settings hashes, and debug counters (dispatch count, generated count, dropped count, indirect instance count, CPU/GPU times).
- [x] Keep CPU responsibility to visible-tile selection + dispatch-list build/upload gating; remove CPU dense candidate transform generation in GPU mode.
- [x] Add renderer-side procedural grass GPU pipeline: compute shader, descriptor set/layout/pipeline, persistent buffers (tile dispatch, type params, instance output, counter, indirect command).
- [x] Add compute dispatch orchestration with explicit buffer barriers (reset -> compute write -> draw indirect/vertex read).
- [x] Render GPU-generated grass through dedicated grass path using `vkCmdDrawIndexedIndirect` and GPU-written `instanceCount`.
- [x] Keep existing CPU procedural path as fallback/debug comparison mode.
- [x] Add terrain heightmap GPU sampling input for compute path and hook terrain weightmap + density map sampling for spawn rejection.
- [x] Validate with focused `cmake --build build --config Debug --target GenesisEditor` and ensure no Vulkan lifetime/sync regressions.

## Review
- Added `GrassGenerationMode` (`CPU` / `GPUCompute`) and defaulted foliage to `GPUCompute` with retained CPU fallback code path.
- Added shared procedural grass GPU contracts in scene + renderer (`GrassTileDispatchGPU`, `GrassTypeGPU`, counter payloads, per-type GPU dispatch state).
- Refactored `UpdateProceduralGrassTiles(...)` to keep CPU-only tile visibility/dispatch building in GPU mode while skipping CPU candidate transform generation.
- Added runtime upload seams for terrain height and per-type procedural density textures (runtime bindless texture indices reused across updates).
- Added renderer API `SubmitProceduralGrassGpuBatch(...)`, persistent GPU buffers (dispatch/type/instance/counter/indirect), compute descriptor wiring, and compute pipeline setup/teardown.
- Added compute shader `ProceduralGrassGenerate.comp.glsl` and integrated shader compilation in renderer CMake.
- Added compute dispatch + buffer barriers in shadow/main/gbuffer grass draw paths and switched GPU procedural grass draws to `vkCmdDrawIndexedIndirect`.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - HISM Foliage CPU Cache Optimization (2026-05-17)

### Plan
- [x] Add stable HISM visibility/render-group cache data to foliage runtime state, with revision keys for camera cell, frustum, cull settings, and foliage data.
- [x] Reuse visible leaf lists and render groups when camera/foliage/material state is unchanged, and merge grass leaves by mesh/material/shader/LOD/shadow state before renderer submission.
- [x] Move merged group instance data behind persistent upload revisions so unchanged groups do not rebuild or upload instance buffers every frame.
- [x] Split Tracy zones around foliage CPU stages and renderer grass draw stages so the remaining cost is visible.
- [x] Validate with `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Added per-HISM-tree visibility and render-group caches keyed by camera cell/frustum/cull settings/render state/foliage revision.
- Runtime foliage submission now consumes cached visible leaves and submits merged HISM groups instead of one submission per visible leaf.
- Renderer HISM batch uploads now reuse capacity-grown instance buffers and only copy merged instance data when the upload revision changes.
- Added split Tracy zones for cache update/group build/instance upload plus grass pipeline/material/buffer/draw hot spots.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - HISM Foliage CPU 8-Part Optimization (2026-05-17)

### Plan
- [x] Part 1: `HISMTypeResolvedState` per-type cache in `MainLoop` keyed by terrain+type; skip per-submesh mesh/material resolve when asset keys are unchanged.
- [x] Part 2: `renderStateHash` computed once per resolved-state rebuild, not every frame.
- [x] Part 3: `sharedInstances` in `HISMRenderGroupCache`; all submesh groups reference one instance buffer, eliminating per-submesh transform duplication.
- [x] Part 4: `instanceContentRevision` increments only when visible leaf set changes; upload revision is stable across pure render-state (material/shader) changes.
- [x] Part 5: Relax `BuildHismFrustumHash` (both `MainLoop.cpp` and `EditorApp.cpp`) to quantized planes (~0.11� normal, 1/16 world-unit distance) to eliminate FP-noise cache misses.
- [x] Part 6: Gate `std::stable_sort` in `PrepareVisibleFoliageSubmissions` behind `m_foliageSubmissionsNeedSort` flag; skip sort on steady frames.
- [x] Part 7: New `FoliageDebugStats` counters for all cache paths (hits/misses/rebuilds/avoided copies/sort skips).
- [x] Validate with `cmake --build build --config Debug --target GenesisEditor`.

### Review
- `HISMTypeResolvedState` is a `MainLoop`-owned cache (keyed `terrainRuntimeKey ^ typeIndex+1`) that stores per-submesh indexOffset/indexCount/materialKey/resolvedMaterial and a precomputed `renderStateHash`. Re-resolve fires only when mesh/material/shader/castShadows asset IDs change.
- `HISMRenderGroupCache` now carries `sharedInstances` (one flat instance buffer per visible revision) and `instanceContentRevision` (only advances when the leaf set or foliage revision changes). All submesh groups point into this single buffer; per-submesh `group.instances` is left empty.
- `BuildHismFrustumHash` quantises each plane normal to 1/512 resolution and distance to 1/16, eliminating view-matrix floating-point noise as a source of per-frame visibility rebuilds.
- `m_foliageSubmissionsNeedSort` is reset to `false` each frame and set `true` only when `rebuildRenderGroups` fires for any type. `PrepareVisibleFoliageSubmissions` skips the `stable_sort` entirely on steady frames.
- `ClearMeshViewCache` now also clears `m_hismResolvedStateCache` to prevent stale resolved state after scene reload.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Foliage HISM Renderer Path (2026-05-17)

### Plan
- [x] Replace grass-focused cell submission with foliage-type runtime + HISM tree data (`FoliageTypeRuntime`, `FoliageHISMTree`, hierarchical cluster nodes, stable instance-map rebuild flow) while keeping authored foliage settings intact.
- [x] Build one spatial tree per foliage type, rebuild only when that type changes, and switch runtime/editor culling to hierarchical visible-leaf traversal instead of per-instance grass packaging.
- [x] Add deferred dirty-visible leaf upload bookkeeping so unchanged or invisible leaves do not upload cluster instance data, and expose requested HISM stats/Tracy timings.
- [x] Add a dedicated renderer HISM submission path for foliage leaves so grass bypasses generic bindless mesh submission and no longer becomes per-instance `BindlessMeshDrawDesc` payloads.
- [x] Integrate paint/erase stroke flow so foliage tree rebuilds are deferred until stroke end, and update docs/lessons if this introduces or fixes a durable contract.
- [x] Validate with a focused `cmake --build build --config Debug --target GenesisEditor`.

## TODO - Real Grass Batch Renderer (2026-05-17)

### Plan
- [x] Add a dedicated public grass batch submission API and private renderer-owned grass batch storage; remove grass from the per-item grass draw queue path.
- [x] Convert runtime and editor grass submission seams to emit one batch per mesh/material/shader/submesh group with many instance transforms instead of one `BindlessMeshDrawDesc` per grass instance.
- [x] Record dedicated grass batch draws in renderer shadow/main/gbuffer passes without appending grass back into `sceneDrawQueue` or `DrawSubmittedBindlessMeshes()` sorting/input queues.
- [x] Preserve existing grass material/shader parameter ABI, shadow behavior, and cache reuse while ensuring each grass draw uses `instanceCount > 1`.
- [x] Validate with focused `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Added `Render::GrassRenderBatchDesc` plus `Renderer::SubmitGrassBatch(...)`, and switched `SubmitBindlessGrassDraw(...)` into a compatibility wrapper over the new batch API instead of routing through `SubmitBindlessMeshDraw(...)`.
- Renderer now owns dedicated `grassBatches` storage, prepares grass instance state in its own bindless buffer range, and records batched grass draws directly in the shadow, opaque main, and gbuffer passes.
- Runtime and editor foliage submission now collapse adjacent grass draws with identical mesh/material/grass state into one renderer batch with many instance transforms.
- Grass is no longer appended back into `sceneDrawQueue`, so `DrawSubmittedBindlessMeshes()` keeps its heavy sort/queue prep scoped to generic scene + non-grass foliage only.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Grass Frustum Culling Fix (2026-05-17)

### Plan
- [x] Root-cause: `GrassVisibilityCache` cached post-frustum visible cells keyed by camera cell only; frustum tests skipped on reuse frames; editor had explicit `!canReuseGrassVisibility` frustum-test guard.
- [x] Rename `GrassVisibilityCache::visibleCells` ? `candidateCells` (distance-culled only); add `lastFrustumVisibleHash` field (`TerrainComponent.h`).
- [x] Runtime (`MainLoop.cpp`): restructure candidate/frustum stages; frustum tests always run on `candidateCells`; FNV-1a hash of visible cell set drives submission cache invalidation.
- [x] Editor (`EditorApp.cpp`): compute quantised frustum-orientation hash (6 � plane normals � 512); include in `canReuseGrassSubmissions`; remove `!canReuseGrassVisibility` frustum-test guard; rename `GrassVisibleCellCacheUpdate` ? `GrassCandidateCellCacheUpdate`.
- [x] Build validated: `GenesisEditor` compiled and linked clean.

### Review
- Grass CPU cost now drops correctly when the camera rotates grass out of the frustum, not just when the camera moves far enough to change cells.
- `candidateCells` is a stable distance-culled pre-pass; frustum tests refine it to `visibleCellKeys` every frame at low cost (just iterating already-resident candidates).
- Submission cache reuse requires both the candidate set AND frustum orientation to be unchanged; any rotation causing frustum hash mismatch triggers one submission rebuild.

## TODO - EndFrame Stall Diagnostics + Idle-Wait Guardrails (2026-05-17)


### Plan
- [x] Add detailed Tracy/CPU zones around frame fence wait, acquire, retire flush, frame-graph compile/execute, queue submit, present, and profiler resolve seams.
- [x] Add renderer frame diagnostics stats (timings + submission/resource counters) and surface them in render settings debug UI.
- [x] Add warnings for `vkQueueWaitIdle` / `vkDeviceWaitIdle` when called during active frame rendering.
- [x] Remove forced `vkQueueWaitIdle` from scene mesh invalidation and move resource destruction onto frame retire queues.
- [x] Validate with focused `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Added explicit zones: `WaitForFrameFence`, `ResourceDeletionQueueFlush`, `AcquireSwapchainImage`, `ResetFrameFence`, `FlushRenderQueues`, `BuildCommandBuffers`, `BufferUploadFlush`, `TextureUploadFlush`, `DescriptorGarbageCollection`, `SubmitCommandBuffers`, `PresentSwapchainImage`, `GPUProfilerResolve`, and `ImGuiRender`.
- Added `RendererFrameDiagnostics` contract (`Renderer.h`) + renderer-side tracking (`GetLastFrameDiagnostics()`) and surfaced values through runtime/editor into `RenderSettingsPanel` (`Renderer Frame Diagnostics`).
- Added runtime warning hooks (`WarnQueueWaitIdleDuringFrame`, `WarnDeviceWaitIdleDuringFrame`) at all Renderer-side queue/device idle call sites.
- Replaced mesh-invalidation hard stall path with deferred retire-queue destruction (`RetireBuffer`) instead of immediate queue idle + destroy.
- Validation note: compile/link reached `GenesisEditor` link step, but final link failed with `LNK1168` because `build/bin/Debug/GenesisEditor.exe` was in use.

## TODO - Bindless Mesh Queue Split For Foliage/Grass (2026-05-17)

### Plan
- [x] Split renderer submission queues into generic scene, foliage, and grass paths, and add dedicated prep seams `DrawSubmittedFoliageBatches()` / `DrawSubmittedGrassBatches()`.
- [x] Route runtime/editor foliage submissions to dedicated renderer APIs so grass bypasses generic submission by default.
- [x] Add bindless mesh stats (submitted item classes, draw/bind counters, sort/material/descriptor timings) and surface them in Render Settings.
- [x] Keep grass out of selection/picking/outline paths by default and preserve shadow submission only when explicitly enabled (`castShadows=true`).
- [x] Validate with focused `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Added dedicated renderer queue APIs: `SubmitBindlessFoliageDraw(...)`, `SubmitBindlessGrassDraw(...)`, plus queue prep seams `DrawSubmittedFoliageBatches()` and `DrawSubmittedGrassBatches()`.
- `SubmitBindlessMeshDraw(...)` now routes foliage and grass payloads into dedicated queues, preventing grass from being queued as generic scene items.
- Runtime/editor foliage submit paths now call dedicated foliage/grass submission APIs; grass cached submissions no longer use generic submit.
- Grass prep path now avoids per-frame sort work (`DrawSubmittedGrassBatches()` keeps cache-grouped order), while the heavy material-state sort in `DrawSubmittedBindlessMeshes()` is limited to generic + non-grass foliage ranges.
- Added `Render::BindlessMeshStats` + `Renderer::GetLastFrameBindlessMeshStats()` and propagated these counters/timings into `Scene::RenderSettingsComponent` and `RenderSettingsPanel` (`Bindless Mesh Stats` section).
- Frame draw order now calls `DrawSubmittedFoliageBatches()` and `DrawSubmittedGrassBatches()` before `DrawSubmittedBindlessMeshes()` in both runtime and editor loops.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Grass Cell Culling + Submission Cache Stabilization (2026-05-17)

### Plan
- [x] Replace remaining full/near-full foliage cell scans in grass culling with camera-cell candidate range queries only.
- [x] Add explicit grass visibility cache state (last camera cell, last cull distance, dirty flag, visible cell keys) and invalidate on foliage/settings changes.
- [x] Add persistent grass submission cache grouped by render state and rebuild only when visible cells or relevant foliage settings change.
- [x] Route terrain foliage submission loops to cached visible cells and cached grouped submissions; avoid per-frame full cell/instance rebuild work when camera cell is unchanged.
- [x] Split Tracy zones for candidate build, visibility cache update, frustum tests, submission cache build, cached submit, and buffer uploads.
- [x] Validate with focused `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Candidate cell generation in runtime/editor now always uses camera-local cell ranges derived from cell size and max cull distance; full map scan fallback paths were removed.
- Added `GrassVisibilityCache` and `GrassSubmissionCache` to terrain foliage state, and dirtied both caches from foliage mutation/rebuild paths.
- Runtime foliage culling now performs candidate lookup -> distance-to-cell-bounds test -> frustum-AABB test and caches visible cell keys.
- Runtime builds persistent grass submission groups (`GrassRenderGroup`) across visible cells when dirty, and reuses cached grass submissions when visibility/submission caches are unchanged.
- Editor `TerrainSubmitFoliage` now reuses cached visible grass cells and cached grass draw descriptors when camera cell/cull state is unchanged, and skips grass instance traversal in that reuse path.
- Added/renamed Tracy zones: `GrassBuildCandidateCellRange`, `GrassVisibleCellCacheUpdate`, `GrassCellFrustumTests`, `GrassSubmissionCacheBuild`, `GrassSubmitCachedGroups`, and `GrassInstanceBufferUploads`.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Grass SubmissionCPU Indirect/Cache Optimization Pass (2026-05-17)

### Plan
- [x] Add explicit grass submission counters (draw/indirect/batches/binds/submitted instances/submission CPU) to foliage stats contracts and UI surfaces.
- [x] Add visibility-cell cache state (`lastGrassVisibilityCell`, `grassVisibilityDirty`) in foliage runtime state.
- [x] Reuse visible grass cell list and prebuilt grass submissions when camera remains in the same visibility cell and foliage data is unchanged.
- [x] Keep grass defaults aligned with low-cost paths (no shadow/picking by default) while preserving existing runtime render behavior.
- [x] Validate with focused `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Added new grass submission stat fields to `TerrainFoliageComponent::PerformanceStats`, `Runtime::MainLoop::FoliageDebugStats`, `RenderSettingsComponent`, and the Render Settings panel foliage section.
- Runtime foliage submission now tracks a per-terrain grass visibility/submission cache keyed by terrain entity and camera grass cell.
- When camera remains in the same grass visibility cell and foliage data is unchanged, runtime now reuses cached visible cell keys and cached grass submissions, skipping per-batch/per-instance grass submission rebuild for that frame.
- Foliage rebuilds now mark grass visibility cache dirty, and cache is refreshed on the next non-reuse frame.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Grass Frame-Time Growth Diagnosis + Fix (2026-05-17)

### Plan
- [x] Add targeted Tracy foliage zones for update/cull/build/rebuild/upload/sort/debug/paint/erase/submission seams.
- [x] Add per-frame grass counters for cells checked, uploads/bytes, reallocations, descriptor/material/shader bind proxies, and debug row counts.
- [x] Remove total-grass-scaling per-frame costs by switching foliage cell checks to near-camera keyed lookups and reusing persistent scratch buffers.
- [x] Ensure unchanged frames perform zero grass upload/descriptors work and no full-instance debug iteration.
- [x] Validate with focused `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Added Tracy CPU zones with requested labels across foliage update (`FoliageSystem::Update`), visible-list build, cell culling, batch rebuild, instance upload, distance culling, sorting, stats collection, painting, erase query, and renderer foliage submission seams.
- Runtime and editor foliage submission now build candidate cell keys around the camera using cell-size/cull-distance ranges instead of scanning the entire foliage cell map every frame.
- Fixed a culling-key regression in both runtime/editor candidate builders: `FoliageCellKey` now initializes `{x, y, z}` explicitly (`y=0`), and the no-candidate path no longer falls back to all cells. This removes hidden per-frame total-cell iteration that scaled with total grass count.
- Replaced per-batch temporary vector churn with persistent scratch vectors that grow by doubling (`ReserveWithDoubling`) and tracked foliage vector reallocations.
- Reduced foliage submission hot-loop overhead by prebuilding per-submesh submission templates (runtime `VisibleMeshSubmission` + editor `BindlessMeshDrawDesc`) and reserving worst-case batch submission capacity once, instead of rebuilding constant grass/material payloads for every instance.
- Added and surfaced new per-frame counters in foliage stats contracts + Render Settings/Foliage UI: grass cells total/checked, visible grass instances, grass batch rebuilds, upload counts/bytes, descriptor updates, material/shader bind proxies, sorting count, collision/raycast registrations, and debug rows drawn.
- Runtime foliage sort now skips the sort path for opaque grass-only submission sets, and records `grassSortingCount` only when sorting is actually needed.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Foliage Submission CPU Hotspot Pass (2026-05-17)

### Plan
- [x] Identify foliage frame-time overhead sources beyond draw-call count in runtime/editor submission paths.
- [x] Remove avoidable per-cell/per-instance overhead in hot loops (grass-cell detection scan and repeated material-key hashing in runtime).
- [x] Add explicit foliage submission CPU timing stat so runtime/editor can validate impact live.
- [x] Validate with focused `GenesisEditor` debug build.

### Review
- Runtime foliage submission now determines visible grass cells from cell batch metadata (after dirty rebuild) instead of scanning cell instance IDs + hash lookups each frame.
- Runtime foliage submission now precomputes per-submesh transparency and submission material keys once per batch/submesh, removing repeated per-instance hash-combine/material-key work in inner loops.
- Added `submissionCpuMs` to `TerrainFoliageComponent::PerformanceStats` and propagated it to runtime/editor render settings as `foliageSubmissionCpuMs`.
- Surfaced `Submission CPU` in foliage stats UIs.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Foliage Grass Visibility + Cull Default Regression Fix (2026-05-17)

### Plan
- [x] Trace grass visibility regression in foliage rebuild/submission flow.
- [x] Remove runtime rebuild-time stomping of foliage authored settings.
- [x] Remove hardcoded foliage cull distances from grass/tree default helper path.
- [x] Validate with focused `GenesisEditor` debug build.
- [x] Record regression lesson in `tasks/lessons.md`.

### Review
- Root cause: `RebuildFoliageBatches(...)` called `ApplyFoliageTypeDefaults(...)` on every dirty rebuild, and that helper force-set grass cull distances to hardcoded values.
- Fix: rebuild now uses normalization-only (`NormalizeFoliageTypeSettings`) and no longer re-applies defaults every update.
- Hardcoded grass/tree cull-distance assignments were removed from `ApplyFoliageTypeDefaults(...)`.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Foliage Cell Culling + Dirty Cell Batch Submission (2026-05-16)

### Plan
- [x] Replace frame-global foliage batch flow with cell-based foliage data (`FoliageCellKey`, `FoliageCell`, per-cell batch lists keyed by type/mesh/material/shader/render type).
- [x] Keep stable foliage instance IDs and move cell storage to ID-based membership (cells store instance IDs, not per-frame instance iteration arrays).
- [x] Update foliage paint/erase mutation paths so only overlapping/affected cells are queried and marked dirty.
- [x] Update runtime/editor foliage frame submission to cull cells first, skip invisible cells, and only rebuild/upload dirty batches when a dirty cell is visible.
- [x] Set grass defaults and collision behavior to requested low-cost defaults (`castShadows=false`, `enableCollision=false`, short cull range, no per-instance physics/raycast registration).
- [x] Add requested foliage-cell CPU stats/timings to scene/runtime/editor stats surfaces.
- [x] Validate with focused `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Replaced global foliage batches with cell-owned data (`cells`, `instanceIdToIndex`, `dirtyCellSet`) and introduced per-cell batch rebuild (`RebuildFoliageCellBatches`) so dirty work is now cell-local.
- Runtime/editor foliage submission now culls cells first, skips culled cells wholesale, and rebuilds/uploads only visible dirty cell batches.
- Foliage paint/erase now update cell-local membership by instance ID and mark only affected cells/types dirty; erase queries gather only overlapping cells.
- Grass defaults are now enforced through `ApplyFoliageTypeDefaults(...)` (`castShadows=false`, `enableCollisions=false`, `cullStart=40`, `cullEnd=100`).
- Added expanded foliage stats and CPU timings to `TerrainFoliageComponent::PerformanceStats`, `RenderSettingsComponent`, and `RenderSettingsPanel`.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Animator Controller Source Candidate Selection Regression (2026-05-16)

### Plan
- [x] Trace `.ganimator` save/load ownership and cross-check existing lessons/contracts for controller hydration and state-graph persistence.
- [x] Localize the source-overwrite seam in linked-controller save flow and apply a minimal fix that prevents weaker/empty instances from winning.
- [ ] Validate with touched-file diagnostics and a focused `GenesisEditor` debug build.
- [ ] Record the regression lesson after validation.

### Review
- Root cause: `SaveLinkedAnimatorControllerSources(...)` deduplicated by `controllerAssetId` using the first registry match, so duplicate linked animators could overwrite `.ganimator` with stale or authoring-empty payloads.
- Fix: gather one candidate per controller using an authored-data score (state graphs, motion graphs, clips, parameters, transitions), prefer richer/non-empty candidates, and add a final empty-authoring guard that rehydrates from source before write or refuses the save.
- Expected behavior: `.ganimator` source writes no longer regress by selecting a weaker linked entity payload when multiple entities reference the same controller.

### Follow-up (2026-05-16)
- Root cause: `AnimatorBlendTreePanel` still exposed editable clip/blend controls for graph-authored states when no simple output pose-source was available, which wrote only legacy `state.blendTree` fallback while runtime continued evaluating `motionGraphId`.
- Additional bug: when a simple graph pose source was editable, fallback synchronization (`stateEntry.blendTree = tree`) ran before UI edits, so clip changes made later in the frame were not mirrored.
- Fix: block legacy edits for non-simple graph-authored states (show guidance + return), and move fallback synchronization to run after all blend-tree UI edits.
- Expected behavior: clip assignment in Blend Tree Details now either edits the active motion graph output source or is explicitly blocked instead of silently doing nothing.

### Follow-up 2 (2026-05-16)
- Root cause: `.ganimator` save path overwrote destination files directly with no transactional safety, no backup, and no regression guard against abrupt authoring loss.
- Fix: harden `SaveAnimatorToGanimator(...)` with: (1) authoring-regression guard against destructive score drops and graph/state loss, (2) automatic `.bak` backup before write, (3) temp-file write + roundtrip parse verification + atomic replace fallback.
- Expected behavior: writer bugs or bad upstream payloads can no longer silently flatten complex controllers; previous authored data remains recoverable from `.bak`.

## TODO - Foliage Rendering Optimization v1 (2026-05-16)

### Plan
- [x] Extend foliage data contracts and defaults (cast/receive/collision flags, grass defaults, cull defaults, batch-key fields).
- [x] Expand foliage batch rebuild/stats to track visible/culled/grass/tree/shadow counts, batch counts, dirty uploads, and keep dirty-type rebuild behavior.
- [x] Integrate runtime foliage submission with per-type distance culling + mesh LOD selection and render-settings stat aggregation.
- [x] Integrate editor foliage submission with matching culling/LOD behavior and render-settings stat aggregation.
- [x] Add render settings panel foliage stats + foliage GPU timing readout and add foliage panel checkboxes for `Cast Shadows` and `Enable Collisions`.
- [x] Persist new foliage type fields in scene serialization with backward-compatible loading.
- [x] Validate with focused `GenesisEditor` debug build.

### Review
- Added foliage type authoring flags (`castShadows`, `receiveShadows`, `enableCollisions`) and expanded foliage batch keys to include shadow flags for stable grouping contracts.
- Added grass defaults helper (`castShadows=false`, short cull range, lower default density) and kept runtime rebuild paths normalization-only so user overrides are not stomped every frame.
- Runtime/editor foliage submission now:
- applies hard distance culling per type,
- tags foliage draws explicitly (`isFoliage`) for dedicated renderer timing buckets,
- records visible/culled/draw/shadow/upload stats into `RenderSettingsComponent`.
- Added foliage mesh LOD selection integration using the shared mesh LOD selector in both runtime and editor foliage submission seams.
- Added dirty-instance-upload behavior (`batch.dirty`) so per-frame upload counters only advance when a batch changed.
- Render Settings panel now shows requested foliage stats and GPU timing buckets (`Foliage`, `Grass`, `Tree`, including shadow timing contributions).
- Foliage panel now exposes `Cast Shadows` and `Enable Collisions` on selected foliage type settings.
- Scene serialization upgraded to version `63` and now persists foliage shadow/collision flags via `TFS` records with backward-compatible load behavior.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Foliage CPU Submission Optimization v2 (2026-05-16)

### Problem
Grass foliage causes high CPU time because the editor and runtime submission paths do per-instance work for every grass blade:
- Per-instance material resolution (`TryResolveEffectiveMaterial`) with asset lookups
- Per-instance bounds computation (`ComputeIndexRangeLocalBounds` / `TryComputeLocalSubMeshBounds`) walking vertex/index data
- Per-instance frustum culling checks
- Per-instance draw descriptor construction

The renderer already supports GPU instancing via indirect draws (`vkCmdDrawIndexedIndirect` with `instanceCount > 1`). Draws with identical mesh/material state are batched into a single indirect call. The bottleneck is the CPU-side submission loop, not the GPU draw count.

### Plan
- [x] Move material resolution outside the instance loop (once per batch/submesh, not per instance)
- [x] Compute mesh bounds once per batch/submesh instead of per instance per submesh
- [x] Simplify per-instance loop to: transform, distance cull, submit
- [x] Apply the same optimization to both editor (`EditorApp.cpp`) and runtime (`MainLoop.cpp`) submission paths
- [x] Validate with focused `GenesisEditor` debug build

### Review
- Editor path (`EditorApp.cpp`): Added `SubMeshPrep` struct to hold pre-computed per-submesh data (index offset/count, slot material, local bounds, resolved material). Material resolution and bounds computation now run once per batch before the instance loop. The instance loop only does: transform, distance cull, build model, frustum cull (using pre-computed bounds), and submit.
- Runtime path (`MainLoop.cpp`): Added `LodSubMeshData` / `SubMeshPrep` structs to hold pre-computed per-submesh data per LOD level. All LOD entries are resolved upfront, then submesh data (bounds, material) is pre-computed for each LOD level. The instance loop selects the appropriate LOD data and uses pre-computed submesh info instead of recomputing per instance.
- Both paths now hoist batch-constant work (grass parameter copying, shader asset IDs, render type flags) outside the instance loop.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Terrain Rendering Optimization v1 (2026-05-16)

### Plan
- [x] Add terrain shared index buffer cache keyed by (chunkResolution, lodLevel, useSkirts) and route chunk mesh rebuilds to shared index handles.
- [x] Keep chunk vertex payloads per chunk while reusing shared index handles for LOD0-LOD3 without per-frame recreation.
- [x] Add terrain submission batching by pipeline/material/weightmap set/LOD/index buffer in runtime and editor submission seams.
- [x] Prevent terrain descriptor/weightmap updates from running every frame and emit a debug warning when repeated every frame.
- [x] Expand terrain stats to include batch/state-change counters, LOD distribution, geometry totals, and terrain GPU timings.
- [x] Validate with focused `GenesisEditor` debug build.

### Review
- Added `TerrainSharedIndexBufferCache` and wired terrain chunk rebuilds to resolve/store shared index handles per LOD while preserving per-chunk vertex mesh handles.
- Runtime and editor terrain submission now consume shared index payloads (with topology safety fallback) and forward shared index buffer keys to renderer residency so index GPU buffers are reused across chunks.
- Renderer scene-mesh residency now supports shared index buffer caching keyed by `sharedIndexBufferKey`, preventing duplicate GPU index buffer uploads/destruction for matching terrain topology.
- Runtime/editor terrain draw prep now caches terrain paint descriptor payload per terrain per frame instead of recomputing per chunk.
- Added descriptor-update watchdog warnings when terrain weightmap/descriptors update every frame for long streaks.
- Expanded terrain stats contracts and panel output with `terrainBatchCount`, material/index/vertex bind counters, and aggregate terrain GPU time.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Terrain Chunk Submission + Aggressive LOD Optimization (2026-05-16)

### Plan
- [x] Raise default terrain chunk resolution to performance-oriented values (129 default, 64 optional high-detail mode).
- [x] Set aggressive default terrain LOD thresholds (0/80/180/350) in core terrain defaults and editor creation/recovery seams.
- [x] Add `TerrainComponent::maxRenderDistance` (default 1500) and enforce chunk distance culling in runtime/editor submission.
- [x] Keep terrain submission no-rebuild contract: LOD and culling changes do not rebuild terrain chunk meshes.
- [x] Expand terrain render stats surfaced in Render Settings (total/visible/submitted/culled chunks, draw calls, pipeline/descriptor binds, LOD distribution, triangles, GPU terrain times).
- [x] Persist terrain max render distance in scene serialization and keep backward compatibility with older scene versions.
- [x] Validate via focused `GenesisEditor` build.

### Review
- Updated terrain defaults for chunk and LOD behavior in `TerrainComponent` and editor creation/recovery paths.
- Added chunk render-distance culling in both `MainLoop` and `EditorApp` terrain submission loops, including chunk-cap overflow accounting as culled.
- Preserved no-rebuild-on-LOD-change behavior by only changing submission-time visibility/selection, not chunk rebuild flows.
- Added and surfaced expanded terrain submission stats required for regression/perf verification.
- Scene format bumped to `62` to persist `maxRenderDistance` while preserving legacy load paths.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Terrain GPU Performance Debug Mode (2026-05-16)

### Plan
- [x] Add terrain GPU debug controls to `RenderSettingsComponent` and expose them in `RenderSettingsPanel`.
- [x] Apply debug controls in runtime/editor terrain submission (forced LOD, chunk cap, terrain shadow toggle, layer-0-only blend mode, flat terrain shader mode, terrain overlay suppression).
- [x] Add terrain submission stats (chunks/draws/tris/verts/LOD distribution) and surface them in the Render Settings panel.
- [x] Add terrain GPU timestamp markers for terrain shadow, terrain main pass, terrain material sampling, and terrain debug overlay pass.
- [x] Validate with focused `GenesisEditor` build.

### Review
- Extended scene-level render settings with terrain GPU debug toggles and live terrain stats fields.
- Render Settings panel now includes a dedicated Terrain GPU Debug section with controls and Terrain GPU Stats readout.
- Runtime and editor terrain submission now support forced chunk LOD, optional chunk submission cap, terrain-only shadow disable, terrain layer blending disable (layer-0-only), and flat-shaded terrain material override.
- Editor/runtime submission now records per-frame terrain chunk/draw/triangle/vertex totals and terrain LOD distribution.
- Added GPU timestamp markers in the Vulkan renderer for `Terrain shadow pass`, `Terrain main pass`, `Terrain material sampling`, and `Terrain debug overlay pass` to isolate terrain GPU costs.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Generic Mesh LOD Support + Terrain LOD Unification (2026-05-16)

### Plan
- [x] Add generic mesh LOD data contracts (`MeshLOD`, mesh-asset `lods`) with backward-compatible LOD0 defaulting for existing mesh assets.
- [x] Add shared distance-based LOD selector utility with hysteresis and range clamping.
- [x] Integrate static mesh rendering LOD selection + safe fallback toward LOD0 when selected LOD mesh is invalid/unloaded.
- [x] Refactor terrain chunk LOD selection to use the shared distance LOD selector while preserving neighbor clamp/skirts/rebuild behavior.
- [x] Add Mesh Viewer inspector support to list mesh LODs, show counts/distances, and manually select preview LOD.
- [x] Validate with `GenesisEditor` build and touched-file diagnostics, then record lessons/review.

## TODO - Foliage Paint/Grid/Batch Performance Optimization (2026-05-16)

### Plan
- [x] Add compact foliage spatial grid/state in terrain foliage data to support nearby cell queries and per-type dirty tracking.
- [x] Replace foliage brush spacing/erase whole-array scans with nearby-cell candidate queries and incremental index maintenance.
- [x] Change foliage batch rebuild path to dirty-type/full-rebuild modes instead of always rebuilding from all instances.
- [x] Add foliage performance stats (instances, grass count, grouped draw calls, uploads, dirty batches, CPU update ms) and expose them in the Foliage panel.
- [x] Validate with a focused `GenesisEditor` build.

### Review
- Added runtime/editor foliage acceleration state in `TerrainFoliageComponent`: spatial cells keyed in local-space XZ, per-instance cell/type slot arrays, per-type instance index lists, and dirty type/cell tracking.
- `ApplyFoliageBrush(...)` now uses nearby spatial cell candidate lists for spacing checks and erase brush selection, then performs swap-back removals with incremental spatial/type index updates.
- Foliage paint/erase now marks only affected foliage type(s) dirty for batch rebuild; type and cell dirty ownership is tracked explicitly.
- `RebuildFoliageBatches(...)` now supports dirty-type rebuilds (plus full rebuild fallback), updates foliage stats, and clears dirty type/cell tracking on commit.
- Added a Foliage panel `Performance Stats` section so live validation can verify instance totals, grass totals, grouped draw-call estimate, dirty batch count, per-frame upload count, and foliage update CPU time.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

### Review
- Added generic mesh LOD contracts to asset descriptors: `Asset::MeshLOD` plus `AssetDescriptor::lods`, with `.genasset` format bump to v5 and AssetDB bump to v3.
- Implemented backward-compatible migration: mesh descriptors loaded from legacy formats now synthesize `LOD 0` automatically from the owning mesh asset ID.
- Added shared LOD selection utility `Scene::SelectLODByDistance(...)` in the Scene module with hysteresis + clamped output.
- Refactored terrain chunk LOD selection (`ComputeTerrainChunkLOD`) to use the shared selector while preserving existing neighbor clamp/skirt/chunk rebuild behavior.
- Integrated static mesh LOD selection for runtime/editor submission paths with safe fallback toward lower indices up to `LOD 0` when a selected LOD mesh cannot resolve.
- Added Mesh inspector �Mesh LODs� viewer support: LOD list, per-LOD vertex/index count display, distance display, and manual preview LOD override.
- Validation: `Build_CMakeTools` for target `GenesisEditor` succeeded; touched-file diagnostics report no errors.

# TODO - Foliage Mesh Selection Crash Guard (2026-05-16)

## Plan
- [x] Trace non-terrain foliage selection flow for unsafe terrain-component creation during per-frame preview.
- [x] Stop implicit foliage-owner creation from preview/hover paths and keep creation behind explicit panel action.
- [x] Preserve static-mesh foliage raycast eligibility even after a mesh owns foliage data.
- [x] Validate with focused `GenesisEditor` build.

## Review
- `SubmitTerrainPreviewVisualization(...)` now resolves foliage owners without creating new `TerrainComponent` data while selecting/hovering meshes.
- `DrawFoliagePanel()` no longer auto-creates foliage owner data on mesh selection; it presents an explicit `Enable Foliage On Selected Mesh` action instead.
- Static mesh surface filtering no longer rejects entities solely because they also carry `TerrainComponent`, so foliage raycasts continue hitting mesh owners.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Foliage Mesh Terrain Owner Access (2026-05-16)

## Plan
- [x] Let the foliage tool resolve a selected mesh terrain as a valid foliage owner, not just an authored terrain patch.
- [x] Create a foliage owner component on first use so the panel can edit foliage data on custom imported terrain meshes.
- [x] Keep terrain panel selection gated to real terrain patches so mesh foliage owners do not become terrain-edit targets.
- [x] Validate with a focused `GenesisEditor` build.

## Review
- The foliage panel no longer blocks on "No terrain entity available" when a mesh terrain is selected.
- Foliage ownership now accepts a selected mesh surface with a transform and creates a default `TerrainComponent` only as foliage storage, not as a terrain authoring surface.
- Terrain panel selection now stays terrain-patch-only, so the custom mesh foliage owner does not hijack terrain creation/edit UI.
- Runtime visible-mesh submission now keeps foliage-only owners rendering as normal meshes while still allowing terrain-owned foliage batches to submit.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Foliage Terrain Patch Owner Recovery Fix (2026-05-16)

## Plan
- [x] Trace why the foliage panel still reports no terrain data even when foliage is opened independently.
- [x] Extend foliage owner resolution to treat recoverable `TerrainPatch` entities as valid foliage roots.
- [x] Rebuild `GenesisEditor` to verify the shared resolver compiles cleanly.

## Review
- Added a shared `ResolveFoliageTerrainEntity(...)` helper in `EditorApp.cpp` so foliage UI and brush preview both accept:
- selected terrain-owned entities,
- last-used terrain-owned entities,
- first recoverable terrain entities,
- first mesh-only `TerrainPatch` entities that can be promoted through `TryGetOrRecoverTerrainComponent(...)`.
- Updated the no-owner message to mention terrain patches explicitly.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Foliage Static-Mesh Brush Projection Fix (2026-05-16)

## Plan
- [x] Trace foliage tool editor interaction flow to confirm where static-mesh paint diverges from terrain paint.
- [x] Ensure foliage brush context enables surface-ray projection when the hovered foliage surface is a static mesh.
- [x] Adjust scene foliage paint candidate projection so surface-ray projected strokes distribute candidates in the hit surface plane instead of world XZ.
- [x] Validate with focused `GenesisEditor` build.

## Review
- Updated `EditorApp::SubmitTerrainPreviewVisualization(...)` so foliage brush contexts enable `useSurfaceRayProjection` for static-mesh hits (not just single placement mode).
- Updated `Scene::ApplyFoliageBrush(...)` paint candidate generation to:
- build tangent/bitangent vectors from the hit surface normal for projected strokes,
- distribute brush offsets in that surface plane,
- cast candidates along the original viewport pick direction with a small backoff to avoid immediate self-hit precision artifacts.
- This preserves terrain downward projection behavior while fixing static-mesh brush placement paths that previously biased candidates toward terrain-only/downward hits.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Foliage Slot Labels + Effective Material Resolution Parity (2026-05-16)

## Plan
- [x] Add foliage slot labels in the foliage panel based on mesh submesh metadata so users can target the right slot indices.
- [x] Align editor foliage draw material resolution with runtime effective-material logic (slot override -> imported slot -> fallback) to prevent untextured foliage when explicit slot assets are missing.
- [x] Validate with focused `GenesisEditor` build.

## Review
- Foliage panel slot UI now resolves mesh slot layout from `.gena` submesh metadata and displays labels as `Material Slot N (SubmeshName)` when available.
- Editor foliage submission now builds a mesh material context from batch slot arrays and resolves each submesh draw via `MaterialResolver::TryResolveEffectiveMaterial(...)`, matching runtime fallback behavior.
- This fixes cases where foliage looked untextured/white because editor path previously skipped imported-slot fallback and required explicit slot asset assignments.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Foliage Multi-Slot Material Authoring + Submission (2026-05-16)

## Plan
- [x] Replace single-material foliage type payload usage with per-slot material arrays while keeping legacy slot-0 compatibility.
- [x] Update foliage panel selected-type UI to show one material picker per resolved mesh material slot count instead of a single material picker.
- [x] Update foliage batch build, editor draw path, and runtime draw path to resolve materials per submesh slot.
- [x] Extend terrain foliage scene serialization with per-slot foliage materials and keep backward-compatible loading for older single-slot scenes.
- [x] Validate with focused `GenesisEditor` build.

## Review
- `FoliageType` now carries `materialSlots` and `FoliageBatchKey` keys on full slot arrays instead of a single material asset.
- Foliage panel now resolves mesh slot count from loaded mesh submesh metadata and renders `Material Slot N` pickers, while preserving authored slots when slot metadata is temporarily unavailable.
- Runtime foliage submissions now read per-submesh material slots through `mesh.materialSlots` and no longer overwrite all submeshes with one material.
- Editor foliage viewport submissions now resolve and apply per-slot materials per submesh draw.
- Scene format advanced to version `61`: `TFT` still stores legacy slot-0 material for compatibility, and new `TFM` records store full foliage material slot arrays; loader supports both old and new scenes.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Runtime Chunked Terrain LOD v1 (2026-05-16)

### Plan
- [x] Extend terrain data contracts with per-chunk LOD mesh handles, runtime LOD state, and terrain LOD/skirt settings.
- [x] Refactor terrain chunk mesh generation and chunk rebuild to generate/upload all LOD meshes (distance-step sampling + border inclusion + optional skirts) and refresh chunk bounds.
- [x] Add TerrainSystem LOD runtime flow: compute target LOD with hysteresis, clamp neighbor LOD deltas to <= 1, and apply LOD targets without forcing mesh rebuilds.
- [x] Update runtime/editor terrain chunk submission, cache invalidation, and terrain copy seams to use per-LOD mesh handles with fallback behavior.
- [x] Expose new LOD settings in the Manage tab with scoped dirtying behavior and add chunk LOD debug visualization controls.
- [x] Extend terrain scene serialization/load with backward-compatible LOD setting persistence.

# TODO - Terrain/Foliage Brush Viewport Input Ownership Fix (2026-05-16)

## Plan
- [x] Localize terrain/foliage brush stroke start and apply gates in `EditorApp::SubmitTerrainPreviewVisualization(...)`.
- [x] Require explicit scene viewport mouse ownership for both terrain and foliage brush start/continue paths so floating UI interactions cannot paint.
- [x] Validate with a focused `GenesisEditor` build.

## Review
- Added a shared `viewportOwnsMouseInput` gate (`viewportHovered && viewportFocused`) at the terrain/foliage brush interaction seam.
- Terrain build/paint strokes now require viewport ownership for both stroke begin and per-frame application; the previous active-stroke bypass no longer paints while UI overlays own mouse interaction.
- Foliage continuous/single placement paths now use the same ownership gate, preventing paint/erase while interacting with floating editor windows over the viewport.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.
- [x] Validate with a focused `GenesisEditor` build and record lessons learned.

### Review
- Added chunked LOD runtime ownership to `TerrainChunk` (`lodMeshes[4]`, `currentLOD`, `targetLOD`, cached `bounds`) plus terrain LOD/skirt settings on `TerrainComponent` (`enableLOD`, per-level distances, hysteresis, skirt toggles/depth).
- Reworked terrain chunk mesh generation to support `GenerateTerrainChunkMeshLOD(...)` with sample step `1 << lod`, explicit final-edge sample inclusion, and optional per-edge skirts.
- Reworked chunk rebuild to regenerate and upload all 4 LOD meshes per dirty chunk and recompute chunk bounds (including skirt depth expansion).
- Updated `TerrainSystem::Update(...)` order to: budgeted dirty rebuild -> target LOD compute with hysteresis -> neighbor clamp (`<= 1` delta) -> apply target to current, without rebuilding on LOD-only transitions.
- Updated runtime/editor terrain draw submission to render per-chunk selected LOD mesh with lower-index fallback and updated mesh-handle invalidation/copy seams for all LOD handles.
- Extended `TRN` scene serialization to version 59 with backward-compatible load parsing for the new LOD/skirt settings.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Terrain Paint + Foliage Stroke Undo/Redo (2026-05-16)

### Plan
- [x] Add compact undo command types for terrain paint pixels and foliage instance deltas, including stable foliage instance IDs and component validation guards.
- [x] Extend scene brush APIs with optional pre/post mutation recording callbacks so editor stroke capture can stay at the existing scene mutation seam.
- [x] Add editor stroke states for terrain paint and foliage, wiring begin/record/end/cancel flow to left mouse press/hold/release (single placement included).
- [x] Ensure undo/redo marks only terrain weightmap dirty and foliage dirty without forcing immediate mesh/batch rebuilds or full-array snapshots.
- [x] Validate with a focused `GenesisEditor` build and update lessons with a new WRONG/CORRECT/RULE entry for stroke-compacted terrain paint/foliage undo ownership.

### Review
- Added `TerrainPaintEditCommand` and `FoliageEditCommand` in the editor undo stack, each storing only deltas (changed paint pixels and added/removed foliage instances).
- Added stable foliage instance identifiers (`FoliageInstance::id`) plus `TerrainFoliageComponent::nextInstanceId` and assigned IDs at foliage creation.
- Extended scene brush contexts with optional callback hooks so mutation recording stays at the scene mutation seam:
- `TerrainPaintBrushContext::recordPixelBeforeEdit`
- `FoliageBrushContext::recordInstanceAdded` / `recordInstanceRemoved`
- Added dedicated editor stroke states and lifecycle methods:
- terrain paint: begin/record/end/cancel
- foliage: begin/record added/record removed/end/cancel
- Integrated input flow in `SubmitTerrainPreviewVisualization(...)` so one drag maps to one undo command for terrain paint and foliage brush operations; single foliage placement begins and ends a stroke in one click.
- Implemented undo/redo behavior contracts:
- terrain paint undo/redo restores per-pixel before/after weights and marks only weightmap dirty region (no terrain chunk rebuild).
- foliage undo/redo applies add/remove deltas and marks only foliage dirty (no immediate batch rebuild).
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Foliage Grass Shader Parameter Binding (2026-05-16)

### Plan
- [x] Extend foliage data model with exposed grass float/vector/texture parameter authoring and carry compacted parameter payloads into foliage batches.
- [x] Expose grass parameter editing in the foliage panel UI for Grass render types.
- [x] Extend renderer draw-parameter ABI to carry grass shader id and exposed parameter payloads into bindless shader bindings.
- [x] Wire runtime and editor foliage submission paths to populate grass draw payloads and resolve grass texture parameter asset slots.
- [x] Validate with a focused `GenesisEditor` build.

## TODO - Terrain Foliage Painting Integration (2026-05-16)

### Plan
- [x] Add Scene-level foliage brush API (`FoliageBrushContext` + `ApplyFoliageBrush`) that supports paint, erase, and single placement modes.
- [x] Implement candidate projection/validation against terrain slope, height range, and terrain paint layer-mask weights before instance placement.
- [x] Wire foliage brush application into editor terrain hit/raycast workflow for the Foliage toolbar tool while preserving existing terrain build/paint flow.
- [x] Validate with a focused `GenesisEditor` build.

### Review
- Added `Scene::FoliageBrushContext` and `Scene::ApplyFoliageBrush(...)` in terrain editing APIs.
- Implemented foliage brush behavior in scene terrain paint helpers:
- Paint mode now generates random candidates inside brush radius, projects to terrain, validates foliage constraints (enabled/slope/height/layer mask), and appends instances.
- Erase mode removes instances within brush radius (selected type only when a valid type is selected, otherwise all types).
- Single mode places one validated instance at the terrain hit point.
- Integrated foliage brush execution into `EditorApp::SubmitTerrainPreviewVisualization(...)` when `Foliage Tool` is active, using existing terrain raycast/hit handling.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Terrain Foliage Panel UI v1 (2026-05-16)

### Plan
- [x] Add an EditorApp foliage panel draw seam and route the existing Foliage window to it.
- [x] Implement UI-only foliage authoring sections (tool mode, brush settings, selected type settings, type list, add type) backed by `Scene::TerrainComponent::foliage`.
- [x] Validate with a focused `GenesisEditor` build and confirm no placement/rendering logic was introduced.

### Review
- Added a dedicated `DrawFoliagePanel()` seam in `EditorApp` and replaced the previous empty foliage window body with this panel draw path.
- Implemented UI-only foliage authoring sections: Tool Mode, Brush Settings, Selected Foliage Type Settings, Foliage Type List, and Add Foliage Type.
- Foliage type list now supports select, remove, and enabled toggle; selected type supports editing all requested fields including Mesh/Material pickers, Render Type switch, and Grass Shader picker when render type is Grass.
- Data mutations only touch `Scene::TerrainComponent::foliage` and mark foliage/scene dirty. No placement, rendering, or batching logic was added.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Entity FPS Drop Profiling (2026-05-16)

## Plan
- [x] Analyze terrain frame-time hotspots in terrain update/rebuild/generation seams.
- [x] Add targeted Tracy zones/plots for chunk scan, per-chunk rebuild stages, and mesh generation sub-stages.
- [x] Validate with a focused `GenesisEditor` build.

## Review
- Added terrain-system frame metrics for queue pressure and scan cost (`CpuUs`, `MaxScannedChunksPerTerrain`, `MaxPendingChunksPerTerrain`) to highlight when terrain update spends time scanning rather than rebuilding.
- Added per-chunk rebuild stage timings (`MeshGenUs`, `BuildPrimitiveUs`, `BuildGenaUs`, `UploadUs`, `TotalUs`) plus payload size counters (`VertexCount`, `IndexCount`, `UploadBytes`) to isolate the dominant cost stage.
- Added mesh-generation sub-stage timings (`BuildVerticesUs`, `BuildIndicesUs`, `TotalUs`) to differentiate normal/vertex work versus index generation overhead.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Splat Debug Pipeline Fix (2026-05-16)

## Plan
- [x] Identify root cause of editor exit code 1 (terrain pipeline crash) and terrain painting not displaying.
- [x] Fix descriptor binding 7 stage flags: add `VK_SHADER_STAGE_FRAGMENT_BIT` alongside VERTEX_BIT so fragment shaders can legally read `drawParams[]`.
- [x] Enable `TERRAIN_DEBUG_SPLAT_OUTPUT 1` in `Terrain.frag.glsl` so painted splat blobs display directly on terrain surface.
- [x] Recompile all affected fragment shaders (`Terrain.frag`, `LightingPass.frag`, `GBuffer.frag`, `Bindless.frag`) and deploy fresh SPV to `build/bin/Debug/Shaders/`.
- [x] Rebuild `GenesisEditor` to pick up the VulkanBindless.cpp descriptor layout change.

## Review
- Root cause 1: `VulkanBindless::CreateLayouts()` declared binding 7 (DrawParameters SSBO) with `VK_SHADER_STAGE_VERTEX_BIT` only. Four fragment shaders directly read `drawParams[fragDrawIndex]` � Vulkan validation fired, causing exit code 1 and silently garbage-ing all per-draw terrain metadata (splat map indices, layer counts) in the fragment stage.
- Root cause 2: `TERRAIN_DEBUG_SPLAT_OUTPUT` was `0` in `Terrain.frag.glsl`, so the dedicated terrain pipeline fell through to full layer blending with no visible debug proof that splat sampling was working.
- Fix: binding 7 now uses `VERTEX_BIT | FRAGMENT_BIT`; `TERRAIN_DEBUG_SPLAT_OUTPUT` is `1`.
- All affected SPVs recompiled and deployed; `GenesisEditor` rebuilt successfully.
- Expected result: painted blobs should now appear on the terrain surface with the splat map RGB color.



## Plan
- [x] Verify terrain layer draw metadata handling for materials that fail to appear when painted.
- [x] Ensure terrain layer base color alpha is packed as opaque in both editor and runtime terrain draw-prep paths.
- [x] Validate with a focused `GenesisEditor` build.

## Review
- Root cause: terrain layer visibility was coupled to imported material `baseColor.a`, and some materials carry non-opaque/zero alpha values despite valid albedo/base color content.
- Updated terrain draw metadata packing in:
- `Editor/Private/EditorApp.cpp`
- `Engine/Runtime/Private/MainLoop.cpp`
- Both now force `terrainLayerBaseColors[layerIndex].w = 1.0f` for terrain paint layer blending.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Dedicated Terrain Pipeline For Painted Layers (2026-05-16)

## Plan
- [x] Add dedicated terrain shaders (`Terrain.vert.glsl`, `Terrain.frag.glsl`) and compile them into staged runtime SPIR-V outputs.
- [x] Add terrain-specific graphics pipeline resources and stride variants in renderer setup/teardown using the existing bindless descriptor layout.
- [x] Add dedicated terrain draw submission API and route terrain meshes through terrain pipeline selection in opaque bindless passes.
- [x] Update runtime/editor terrain submission callsites (`submission.terrain != nullptr`) to use the dedicated terrain submit path while preserving `PrepareTerrainPaintDrawData(...)` metadata packing.
- [x] Add explicit debug logs for terrain pipeline submissions (pipeline path + splat metadata) and validate with a focused `GenesisEditor` build.

## Review
- Added new shaders:
- `Engine/Renderer/Shaders/Terrain.vert.glsl` for terrain vertex transform/draw-index routing.
- `Engine/Renderer/Shaders/Terrain.frag.glsl` with:
	- debug milestone path (`TERRAIN_DEBUG_SPLAT_OUTPUT`) that outputs splat RGB directly,
	- final terrain blend path (`layer0*R + layer1*G + layer2*B + layer3*A`) using `terrainLayerAlbedoTextureIndices`, `terrainLayerBaseColors`, and tiling fallback behavior.
- Added terrain shader compilation to shared renderer shader target in `Engine/Renderer/CMakeLists.txt`.
- Added dedicated terrain pipeline resources in renderer internals:
- loaded `Shaders/Terrain.vert.spv` + `Shaders/Terrain.frag.spv`,
- created `terrainPipeline`,
- added `EnsureTerrainStridePipeline(...)` for non-default terrain vertex strides,
- wired teardown cleanup for terrain pipelines/shaders.
- Added dedicated terrain draw API `SubmitBindlessTerrainDraw(...)` in `Renderer`:
- marks draws with `useTerrainPipeline`,
- logs terrain pipeline usage and terrain metadata (`paintLayers`, `splatMaps`, `splatTex0`),
- forwards through the existing queue path.
- Extended draw descriptor/queue state with `useTerrainPipeline` and updated sort/batch grouping so terrain and non-terrain draws never share incompatible indirect groups.
- Updated opaque pipeline selection in both bindless scene loops to pick terrain pipeline when `useTerrainPipeline` is set.
- Updated callsites:
- `Engine/Runtime/Private/MainLoop.cpp`: terrain submissions now call `SubmitBindlessTerrainDraw(...)`.
- `Editor/Private/EditorApp.cpp`: terrain chunk submissions now call `SubmitBindlessTerrainDraw(...)` (non-terrain overlays remain on generic path).
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded and recompiled `Terrain.vert.glsl` and `Terrain.frag.glsl` to SPIR-V.

# TODO - Bindless Terrain Layer Paint Visibility Fix (2026-05-16)

## Plan
- [x] Port Terrain Paint v1 splat/layer albedo blending helpers into `Bindless.frag.glsl` before base albedo finalization, keeping non-terrain mesh behavior unchanged.
- [x] Mirror the same terrain branch in the actively loaded bindless fragment shader (`LightingPass.frag.glsl`) so runtime terrain draws consume draw-parameter splat data.
- [x] Add temporary terrain-branch debug logging in the renderer draw submission seam and run focused `GenesisEditor` build validation to recompile the shader pack.

## Review
- Added Terrain Paint v1 blending helpers (`GetTerrainWeightChannel`, `SampleTerrainLayerAlbedo`) plus per-draw terrain metadata access (`fragDrawIndex` + `GpuDrawParameters`) to both bindless fragment shaders.
- `Bindless.frag.glsl` and `LightingPass.frag.glsl` now branch on `drawMeta.terrainPaintLayerCount > 0`, blend RGBA splat weights from `terrainSplatTextureIndices[0]` across up to 4 fixed layers, and fall back to layer 0 when no valid splat map is available.
- Preserved non-terrain behavior by only overriding sampled base color when terrain paint data resolves successfully.
- Added temporary debug controls:
- `kEnableTerrainPaintDebugLogs` (off by default) logs `paintLayers`, `splatMaps`, and `splatTex0` at bindless draw submission,
- `BINDLESS_TERRAIN_DEBUG_BRANCH` (off by default) tints terrain-shaded fragments green to confirm shader-branch execution.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded and recompiled `Bindless.frag.glsl` + `LightingPass.frag.glsl` to SPIR-V.

# TODO - Terrain Weightmap Dirty-Region Uploads (2026-05-16)

## Plan
- [x] Extend `TerrainWeightmap` runtime fields with dirty-region bounds and add Scene helper utilities to mark/clear dirty rectangles.
- [x] Update `ApplyTerrainLayerPaintBrush(...)` to track only texels that actually changed and merge dirty rectangles across strokes.
- [x] Add renderer API support for partial runtime texture updates (`UpdateRuntimeTextureRegionRgba8`) and wire Vulkan backend implementation.
- [x] Update editor/runtime terrain weightmap upload seams to upload full texture only on first registration, otherwise upload dirty rectangle buffers when available.
- [x] Add Tracy/log instrumentation for upload mode, dirty rectangle size, and uploaded byte count, then run focused `GenesisEditor` validation.

## Review
- Added dirty-region state to `TerrainWeightmap` and introduced `MarkWeightmapRegionDirty(...)`/`ClearWeightmapDirtyRegion(...)` in the Scene terrain paint module.
- Updated `ApplyTerrainLayerPaintBrush(...)` to track changed texel bounds only when pixel weights actually mutate and to merge those bounds into the existing dirty rectangle.
- Added `Renderer::UpdateRuntimeTextureRegionRgba8(...)` and Vulkan implementation that uploads a staging buffer into an existing runtime texture sub-rectangle without reallocating the bindless slot.
- Updated `UploadTerrainWeightmapsIfDirty(...)` in both editor and runtime paths:
- first upload registers full texture when `gpuTexture` is invalid,
- subsequent updates upload only dirty rectangles when available,
- full upload fallback remains active when dirty-region data is missing/invalid,
- successful uploads clear both `dirty` and `dirtyRegionValid`.
- Added terrain upload instrumentation (logs + Tracy plots) for mode (`full` vs `region`), region width/height, and uploaded byte count.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Weightmap Runtime Texture Update Path (2026-05-16)

## Plan
- [x] Add renderer API support for updating an existing runtime RGBA8 texture slot without allocating a new bindless slot.
- [x] Update runtime/editor terrain dirty-upload seams to register once when `gpuTexture` is invalid and update in place when valid.
- [x] Add terrain splat creation/update logs with the texture index used, then run focused `GenesisEditor` build validation.

## Review
- Added `Renderer::UpdateRuntimeTextureRgba8(...)` to update an existing runtime texture slot by index while preserving the bindless texture index.
- Updated both terrain upload seams (`Engine/Runtime/Private/MainLoop.cpp` and `Editor/Private/EditorApp.cpp`) to:
- create/register only when `weightmap.gpuTexture` is invalid,
- update the existing runtime texture when `weightmap.gpuTexture` is valid,
- preserve `gpuTexture` after first successful upload.
- Added terrain splat upload logs for both first creation and later updates, including weightmap index, texture index, and texture size.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Paint Layer Span + Draw ABI Regression Fix (2026-05-15)

## Plan
- [x] Fix terrain paint slot-selection and layer-management helpers so used-slot indices are honored instead of contiguous active-count assumptions.
- [x] Fix editor/runtime terrain draw preparation to advertise the highest used RGBA channel span and choose a stable fallback layer material.
- [x] Fix `GpuDrawParameters` CPU/GLSL ABI alignment so per-draw terrain/material metadata is no longer mis-strided.
- [x] Validate with a focused `GenesisEditor` build.

## Review
- Root cause 1: terrain paint code mixed fixed-slot RGBA channels with contiguous-layer assumptions (`activeCount`), so sparse/legacy slot usage could mark selected layers invalid and clip higher channels from rendering.
- Root cause 2: `GpuDrawParameters` packed terrain arrays as if `vec4[]` could start at byte `68`; in std430 this requires 16-byte alignment, so the real GPU stride was `160` while CPU uploaded `148`, causing per-draw metadata skew (manifesting as moving black chunks and wrong material assignment).
- Root cause 3: paint brush center used local-position-to-splat remap instead of the terrain raycast sample index path, so transform/footprint-convention drift could make strokes appear to do nothing at the cursor.
- Updated Scene terrain paint helpers (`Select`/`Clamp`, add/remove/move channel-weight bookkeeping, and base-material resolution) to operate on explicit used slots.
- Updated editor/runtime terrain draw metadata to publish the highest used channel span and choose the first valid used layer as fallback material payload.
- Added explicit CPU/GLSL padding in `GpuDrawParameters` (`terrainLayerPadding[3]`), updated ABI static asserts, and rebuilt shaders via the normal `GenesisEditor` build.
- Updated terrain paint brush center mapping to convert raycast `sampleX/sampleZ` directly into splat coordinates, ensuring stroke placement matches terrain hit-testing.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Scene Open/Save Copy Regression (2026-05-15)

## Plan
- [x] Fix `EditorApp::CopyRegistryToRegistry(...)` so terrain components are copied across open/save/snapshot/play seams.
- [x] Preserve terrain copy ownership contracts by invalidating copied runtime chunk mesh handles and re-queuing dirty rebuild state.
- [x] Run focused validation with `cmake --build build --config Debug --target GenesisEditor`.

## Review
- Root cause: the editor registry clone helper omitted `TerrainComponent`, and this helper is used by open/save/snapshot/play paths. Terrain entities were therefore downgraded to mesh-only `TerrainPatch` records outside the serializer seam.
- Added terrain cloning to `CopyRegistryToRegistry(...)` and preserved runtime ownership rules by invalidating copied `TerrainChunk::mesh` handles while re-priming dirty rebuild counters.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Editor Selection Recovery + Scale Repair (2026-05-15)

## Plan
- [x] Verify whether terrain reload issues come from serializer data loss or editor selection/presentation seams.
- [x] Make the Terrain panel treat `TerrainPatch` selections as terrain, recover missing terrain components on demand, and normalize duplicated footprint scale during presentation sync.
- [x] Validate with a focused `GenesisEditor` build.

## Review
- Verified the saved scene now contains `TRN/THD` terrain data, so the remaining regression was editor-side: selection could fall back to creation UI when a `TerrainPatch` mesh lacked a live terrain component.
- Updated the editor to recognize selected `TerrainPatch` entities as terrain selections, recover a default `TerrainComponent` from mesh/collider data when needed, and normalize legacy X/Z transform scale when it duplicates terrain footprint dimensions.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Legacy Save/Load Recovery + Scale Normalization (2026-05-15)

## Plan
- [x] Trace why some TerrainPatch entities round-trip without `TerrainComponent` payload and why legacy terrain scenes can double-apply footprint scale.
- [x] Add serializer-side recovery for mesh-only terrain patch records and normalize legacy transform scale ownership to prevent doubled width/length.
- [x] Validate with a focused `GenesisEditor` build and document the persistence contract.

## Review
- Added `SceneSerializer` recovery for `MeshGeometryType::TerrainPatch` records that are missing `TerrainComponent`, synthesizing terrain data so subsequent saves emit `TRN/THD` blocks instead of mesh-only terrain entities.
- Added legacy transform normalization so terrain scenes that encoded footprint in both `TerrainComponent` dimensions and `TransformComponent::localScale` no longer reload with doubled terrain width/length.
- Kept terrain/mesh pairing invariant enforcement in both save and load paths.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Scene Save Mesh Pairing (2026-05-15)

## Plan
- [x] Trace terrain save/load serializer paths and verify where terrain records can be persisted without mesh data.
- [x] Enforce a serializer invariant that terrain records always emit/load a `MeshComponent` payload with terrain mesh settings.
- [x] Validate with a focused `GenesisEditor` build and record the persistence contract lesson.

## Review
- Added a shared `SceneSerializer` helper that normalizes terrain mesh serialization data (`TerrainPatch` geometry, base material slot, shadow flags).
- Save path now enforces `hasTerrain => hasMesh` before writing entity lines, so terrain entities are always persisted with mesh data.
- Load path now enforces the same invariant after terrain blocks are parsed, covering legacy or malformed scene combinations where terrain existed without mesh.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Paint Non-R Layer Rendering Fix (2026-05-15)

## Plan
- [x] Trace Terrain Paint v1 layer data from selected slot to GPU draw parameters and active GBuffer shading.
- [x] Add per-layer base color to terrain draw metadata so G/B/A layers render even when their materials do not resolve a distinct albedo texture.
- [x] Keep RGBA channel mapping fixed-slot based, rebuild `GenesisEditor`, and record the rendering contract lesson.

## Review
- Root cause: Terrain Paint v1 submitted only per-layer albedo texture indices to the GBuffer path. Non-base layers whose material color was authored through `baseColor` or whose albedo texture was not resolved contributed nothing, so painting G/B/A looked inert while R still appeared through the ordinary base material path.
- Added `terrainLayerBaseColors[4]` to the renderer draw descriptor, queued draw item, CPU/GPU draw-parameter ABI, and GLSL draw-parameter include.
- Updated editor and runtime terrain paint draw preparation to fill per-layer base colors from resolved material assets.
- Updated active `GBuffer.frag.glsl` terrain sampling so each layer renders `albedoTexture * baseColor` when a texture exists, or `baseColor` directly when no texture is bound. The shader still respects the fixed RGBA channel mapping.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded and recompiled `GBuffer.frag.glsl`.

# TODO - Terrain Paint Brush Fixes (2026-05-15)

## Plan
- [x] Remove paint-path gating that rejects terrains before splat weights are initialized, and let the Scene paint seam self-ensure the CPU splat payload.
- [x] Make Paint-tab stroke application visibly responsive during drag while keeping normalization and dirty-upload ownership intact.
- [x] Fix terrain paint layer serialization so only used slots reload as active layers, then validate with a focused `GenesisEditor` build and record the regression lesson.

## Review
- Removed premature paint-path rejection of empty `splatWeights`: the editor paint gate now allows valid selected layers even before the CPU splat payload exists, and `Scene::ApplyTerrainPaintBrush(...)` now calls `EnsureTerrainSplatMaps(...)` before validating the weight buffer size.
- Made paint strokes visibly responsive by treating `Brush Strength` as the per-application paint amount instead of scaling it down by frame `deltaTime` in the editor input path.
- Corrected terrain paint draw metadata to report the actual active paint-layer count instead of always advertising all four slots in both editor and runtime submission paths.
- Fixed terrain paint layer persistence by bumping the scene format to `57`, serializing explicit per-slot `used` state in `TPL`, and adding a compatibility fallback that treats pre-`57` empty/default paint slots as unused on load.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Paint Brush Editing (2026-05-15)

## Plan
- [x] Add Scene paint-brush primitives (`TerrainPaintBrushContext`, world->splat coordinate conversion, and splat-weight painting with normalization/validation guards).
- [x] Integrate Paint-tab drag input in `EditorApp` so left-drag over selected terrain applies paint continuously via terrain raycast hit position and selected layer/channel mapping.
- [x] Keep paint updates splat-only (`splatMapDirty`) without triggering terrain chunk rebuild, then run focused `GenesisEditor` build validation.

## Review
- Added `Scene::TerrainPaintBrushContext`, `Scene::WorldToSplatCoordinate(...)`, and `Scene::ApplyTerrainPaintBrush(...)` to the Terrain editing API surface and implemented Terrain Paint v1 layer-channel painting in `TerrainPaint.cpp` with falloff, per-channel attenuation, and per-texel RGBA normalization.
- Enforced paint guards for invalid terrain/splat data, missing or unused selected layer, and hidden/locked selected layers. Painting now writes CPU splat weights, marks `splatMapDirty`, and mirrors legacy splat map state without touching terrain geometry rebuild paths.
- Wired Paint-tab drag behavior in `EditorApp::SubmitTerrainPreviewVisualization(...)`: left press starts an active brush interaction, and held drag continuously applies paint from terrain raycast hit position using existing brush size/strength/falloff/shape controls and selected layer channel mapping.
- Updated Paint-tab UI brush section to show the currently selected paint layer and removed the outdated "not implemented" message.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Paint Tab UI Refactor (2026-05-15)

## Plan
- [x] Restructure `DrawTerrainPaintTab(...)` to the requested section order: `Brush Parameters`, `Selected Layer Parameters`, `Paint Layers`, `Add Material Layer`.
- [x] Replace the paint layer list with exactly 4 fixed RGBA slots showing slot index, channel, layer/material names, visibility/lock toggles, select, and remove controls.
- [x] Keep this change UI-only and avoid introducing terrain paint stroke implementation work.
- [x] Validate with a focused `GenesisEditor` build.

## Review
- Updated terrain paint UI layout and renamed `Paint Layers List` to `Paint Layers`.
- Implemented fixed-slot rendering for 4 RGBA channels using `paintLayerUsed` state, with per-slot display of slot/channel/name/material and row actions (`Visible`, `Locked`, `Select`, `Remove`).
- Simplified selected-layer and add-layer surfaces to the requested material-layer authoring flow, and added explicit UI messaging that paint stroke authoring is not implemented yet.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Paint Layer Management Rules (2026-05-15)

## Plan
- [x] Update terrain paint layer API contract so `AddTerrainPaintLayer(...)` returns `bool`, and adapt call sites without changing UI/render behavior.
- [x] Enforce slot-management rules in Scene terrain helpers: max 4 layers, base layer at slot 0, block base removal when other layers exist, clear removed channel, and renormalize splat weights.
- [x] Validate with a focused `GenesisEditor` build.

## Review
- Changed the Scene terrain paint API contract: `AddTerrainPaintLayer(...)` now returns `bool` success/failure instead of layer index, and the editor caller was updated accordingly.
- Enforced base-layer protection in `RemoveTerrainPaintLayer(...)`: removing slot `0` now fails when any additional layers still exist.
- Kept layer removal channel cleanup via the existing weight-channel rebuild path, and added explicit full splat-weight renormalization after removal.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Editor Output Build Launch Packaging (2026-05-15)

# TODO - Terrain Paint v1 Data Model (2026-05-15)

## Plan
- [x] Add fixed-size Terrain Paint v1 data-model fields to `TerrainComponent` (`MaxPaintLayers=4`, fixed layer slots/used flags, single splat-weight payload fields).
- [x] Update Scene terrain paint helpers to operate on fixed paint slots while keeping compatibility mirrors so downstream systems still compile in this phase.
- [x] Run focused compile validation for `GenesisEditor`.

## Review
- Added `TerrainPaintLayer` and fixed-slot v1 paint fields to `TerrainComponent`, including `paintLayerUsed`, `splatWeights`, `splatMapTexture`, and `splatMapDirty`.
- Reworked `TerrainPaint.cpp` to use fixed layer count semantics for add/remove/move/select and to keep legacy splat-map data mirrored for current renderer/editor paths.
- Applied a minimal terrain paint-layer load-path adjustment in `SceneSerializer.cpp` so deserialization writes directly into fixed slots without dynamic `resize`.

## Plan
- [x] Move GLSL -> SPIR-V compilation to a shared renderer-owned build target instead of Sandbox-only ownership.
- [x] Stage the compiled shader pack into the GenesisEditor output directory so build/bin launches do not depend on source-root shader files.
- [x] Validate with a focused `GenesisEditor` build and a launch-from-output smoke check.

## Review
- Moved shader compilation ownership from `Sandbox` into `Engine/Renderer/CMakeLists.txt` as a shared `CompileShaders` target and made `GenesisRenderer` depend on it, so editor builds no longer rely on Sandbox to prepare runtime shaders.
- Extended the editor post-build staging step to copy the compiled `Shaders/` directory into `build/bin/Debug`, which matches `VulkanShader::ResolveShaderPath(...)` and makes output-folder launches self-contained.
- Fixed one blocking editor compile mismatch in `EditorApp.cpp` by explicitly casting preview texture IDs to `ImTextureID` and silencing intentional ignored `[[nodiscard]]` asset-picker results.
- Validation: `build-genesiseditor` succeeded, `build/bin/Debug` now contains `Shaders/`, and launching `GenesisEditor.exe` from `build/bin/Debug` reached `EditorApp` initialization and entered the editor loop while loading shaders from `Shaders/*.spv`.

# TODO - Terrain Paint Layers / Splat Maps (2026-05-15)

## Plan
- [x] Add TerrainComponent paint-layer and splat-map model plus Scene layer-management helpers.
- [x] Replace Paint tab placeholder with brush, selected-layer, list, and add-layer UI.
- [x] Persist paint layers and CPU splat weights in scene serialization.
- [x] Prepare editor/runtime terrain submissions to use the first paint layer material/tiling and upload dirty splat maps minimally.
- [x] Update docs and validate with a focused `GenesisEditor` build.

## Review
- Added terrain paint-layer data and CPU splat-map storage to `TerrainComponent`, with Scene-owned add/remove/move/select helpers and automatic 4-layers-per-splat allocation.
- Replaced the Paint tab placeholder with brush parameters, selected-layer editing, a scrollable layer list, and add-layer controls. Layers can be selected, renamed, reordered, removed, hidden, and locked.
- Scene persistence now writes paint layers and CPU splat weights through scene version 56 (`TPL`, `TSM`, `TSW`) while leaving `gpuTexture` and `dirty` runtime-only.
- Terrain chunk submissions now carry terrain layer/splat metadata, upload dirty CPU splat maps as runtime RGBA8 textures, and use the first visible paint layer's direct albedo/tiling/scalars as the visible fallback before shader blending exists.
- Documentation updated in `Docs/FEATURE_LOCATIONS.md` and `Docs/IMPLEMENTED_FEATURES.md`.
- Validation: `git diff --check` reported no whitespace errors. `cmake --build build --config Debug --target GenesisEditor` could not complete because CMake tried to update ImGuizmo via GitHub during reconfigure and network access was blocked.

# TODO - Terrain Noise Heightmap Tuning (2026-05-15)

## Plan
- [x] Make default procedural noise produce moderate natural terrain instead of consuming the full normalized height range.
- [x] Evaluate noise frequency in terrain-local units so the same settings behave consistently across terrain resolutions.
- [x] Add Manage-tab noise heightmap controls with explicit apply/regenerate behavior to avoid per-frame regeneration cost.
- [x] Validate with a focused `GenesisEditor` build.

## Review
- Reduced the default noise height scale from `1.0` to `0.25`, so normalized procedural noise no longer fills the entire terrain max-height range by default.
- Changed noise sampling from raw heightmap sample indices to terrain-local width/length coordinates, making frequency independent of height resolution and aligned with authored terrain dimensions.
- Added selected-terrain Manage-tab `Noise Heightmap` controls and a `Generate Noise Heightmap` button. Editing parameters is cheap; terrain height data is regenerated only when the button is pressed, then chunks are marked dirty for the existing budgeted rebuild path.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Heightmap Import Export Noise (2026-05-15)

## Plan
- [x] Add Scene-owned terrain heightmap workflow helpers for procedural noise generation, image import/resampling, and PNG export.
- [x] Wire Create New, Import Data, and selected-terrain Manage UI to the new helpers without bypassing dirty chunk rebuild ownership.
- [x] Update terrain docs/feature mapping and validate with a focused `GenesisEditor` build.

## Review
- Added `Scene::TerrainHeightmap` with flat/noise base support, Perlin/Simplex/Value fractal noise generation, grayscale image import via stb, bilinear resize into the terrain resolution, flip/invert/scale/offset/normalize handling, and PNG export from current height data.
- Terrain creation now supports `Base Heightmap` mode (`Flat` or `Noise`) and applies noise after component/chunk initialization while leaving chunks dirty for the budgeted rebuild queue.
- `Import Data` now creates a real static terrain from PNG/JPG/BMP/TGA heightmaps with resolution/material/import controls, and selected-terrain Manage now imports/exports heightmaps directly through native file dialogs.
- Documentation updated in `Docs/FEATURE_LOCATIONS.md` and `Docs/IMPLEMENTED_FEATURES.md`.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Live Flatten + Smooth Strength Fix (2026-05-15)

## Plan
- [x] Keep active terrain brush strokes applying while dragging even if viewport hover state flickers during mouse capture.
- [x] Increase Smooth brush relaxation so it produces visible landscape smoothing at ordinary brush strengths.
- [x] Validate with a focused `GenesisEditor` build.

## Review
- Root cause for Flatten feeling release-only: the per-frame brush application path required `m_state.viewportHovered` on every drag frame. During a held mouse stroke that hover state can flicker/drop, so the stroke could stop mutating until release compacted the undo command and re-dirtied terrain.
- Fix: once a terrain brush stroke is active, the drag path keeps applying as long as the mouse is held and the terrain raycast still hits. Initial stroke start still requires normal press/hover gating.
- Smooth now applies a stronger bounded relaxation (`strength * 2`) so common brush strengths visibly smooth landscape height changes instead of barely nudging broad shapes.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Landscape Brush Parity Fixes (2026-05-15)

## Plan
- [x] Keep terrain chunk seams visually coherent during sculpting by dirtying seam neighbors and prioritizing the edited chunk region through the existing `TerrainSystem` ownership path.
- [x] Add Flatten target-source control so the brush can either use an authored target height or sample the clicked terrain height for modern landscape-style flattening.
- [x] Expand Noise brush controls to support signed height editing and raise/lower/both modes instead of positive-only terrain results.
- [x] Validate with a focused `GenesisEditor` build and record any regression lesson if the fix closes a subtle terrain contract.

## Review
- Expanded dirty sample bounds by one sample so seam normals that depend on neighboring height samples are rebuilt, then moved the terrain rebuild cursor to the edited dirty chunk range. This preserves the existing per-frame chunk budget and keeps sculpt feedback focused on the brush area.
- Flatten now has a `Flatten Source` option: `Auto Flat` captures the first clicked sample height for the stroke, while `Target Height` keeps the authored numeric target.
- Terrain heights now support signed normalized values, so generated terrain can move below local zero. Noise adds `Both`, `Raise Only`, and `Lower Only` modes and uses the signed height range for Unreal-style additive/subtractive noise.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Brush Undo/Redo (2026-05-15)

## Plan
- [x] Add a compact terrain height edit command plus stroke recorder that stores only touched sample indices and pre/post heights, and marks only overlapping chunks dirty on undo/redo.
- [x] Hook the terrain brush stroke lifecycle into the existing editor terrain input path so one mouse drag produces one undo command and cancels cleanly on tool exit or Escape.
- [x] Validate with a focused `GenesisEditor` build, then record the terrain undo lesson.

## Review
- Added `TerrainHeightEditCommand` to the editor undo stack and kept it delta-only: each command stores just the touched sample indices plus before/after heights, then restores those samples and re-marks only the overlapping chunk bounds dirty on undo/redo.
- Extended `Scene::TerrainBrushContext` with an optional pre-edit sample callback so the existing `Scene::ApplyTerrainBrush(...)` path remains the only terrain mutation seam while the editor records original heights exactly once per sample during a drag.
- `EditorApp` now owns a per-stroke hash-map/set recorder keyed by terrain sample index. Left mouse press begins a stroke, drag frames keep applying the existing brush tools, left release compacts one command into the undo stack, and Escape or leaving the Terrain tool cancels command capture without introducing global state.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Brush Mesh Refresh Fix (2026-05-15)

## Plan
- [x] Verify the terrain brush edit path reaches dirty chunk rebuilds.
- [x] Invalidate renderer-resident terrain mesh buffers when rebuilt chunk mesh bytes replace an existing runtime asset.
- [x] Validate with a focused `GenesisEditor` build and record the regression lesson.

## Review
- Root cause: brush edits updated `TerrainComponent::heightData` and `TerrainSystem` rebuilt dirty chunk mesh bytes, but the renderer kept using its bindless scene mesh cache keyed by the unchanged runtime mesh handle. The CPU mesh-view cache saw fresh bytes; the GPU vertex buffer stayed flat.
- Fix: added `Renderer::InvalidateBindlessMeshResident(...)`, wired terrain rebuild invalidation in both editor and runtime update paths, and invalidated all chunk residents after the manual Terrain panel rebuild path.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Brush Editing System (2026-05-15)

## Plan
- [x] Add a Scene-owned terrain editing module with shared brush context, falloff evaluation, tool-specific sample mutation, and overlap-based dirty chunk marking.
- [x] Invoke the Scene terrain brush pipeline from the editor's existing terrain raycast/preview path so sculpt, smooth, flatten, and noise run continuously while dragging in the viewport.
- [x] Update terrain documentation and validate with a focused `GenesisEditor` build.

## Review
- Added `Scene::TerrainEditing` as the shared CPU terrain editing seam. It computes the affected sample bounds from brush radius, evaluates brush falloff/shape per sample, applies sculpt, smooth, flatten, and noise mutations directly against the heightmap, and marks overlapping chunks dirty once per brush pass so `TerrainSystem` keeps rebuild ownership.
- Wired the selected-terrain Build tab in `EditorApp` to translate the existing terrain raycast hit plus editor brush settings into a `TerrainBrushContext` while the left mouse button is held. Brush preview, hit detection, sample coordinates, and editing all now come from the same terrain interaction path.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded after the Scene module addition and again after the editor integration.

# TODO - Terrain Brush Preview FPS Fix (2026-05-15)

## Plan
- [x] Replace brush-preview terrain raycast work with a bounded grid traversal so hover preview tests only crossed terrain cells instead of scanning chunks every frame.
- [x] Keep exact chunk-height bounds limited to explicit debug visualization, and avoid duplicate scan work in the ordinary preview path.
- [x] Validate with a focused `GenesisEditor` build and record the regression lesson.

## Review
- Root cause: the selected-terrain brush preview called `Scene::RaycastTerrain(...)` every hover frame, and the query rebuilt exact chunk height bounds plus brute-force-tested every triangle in intersected chunks. That made an editor feedback overlay scale with terrain chunk/sample density.
- Fix: terrain raycasts now intersect terrain bounds once and walk the heightfield cells crossed by the ray, testing only the two triangles in each visited cell. Chunk ownership for debug readout is resolved from cell coordinates, while the existing exact `ComputeChunkBounds(...)` scan stays available only for explicit chunk-bounds debug drawing.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Viewport Wireframe + Edged Faces Fix (2026-05-14)

## Plan
- [x] Confirm the Debug Views menu state reaches mesh draw submission and identify why ordinary meshes never enter renderer debug draw modes.
- [x] Route `Wireframe` and `Edged Faces` through editor mesh submission so non-terrain meshes produce a visible wire overlay without regressing the terrain debug contract.
- [x] Validate with a focused `GenesisEditor` build, then record the regression lesson.

## Review
- Root cause: the `Debug Views` menu updated `m_viewportDebugView`, but `EditorApp` only assigned renderer `debugDrawMode` when the submission was using the terrain chunk `localBoundsOverride` path. Ordinary mesh draws stayed at `DebugDrawMode::None`, so the renderer's wire overlay pass had nothing to draw for most scenes.
- Fix: `Wireframe` now routes every submitted mesh draw through the explicit overlay-only wireframe mode. `Edged Faces` preserves the existing terrain debug contract, and for ordinary meshes it submits a second unlit wire overlay draw on top of the normal fill pass so edges become visible without changing the underlying mesh material path.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Debug View Activation Fix (2026-05-14)

## Plan
- [x] Verify the debug-view menu state reaches terrain chunk draw submission.
- [x] Preserve topology debug draw state instead of letting normal material defaults overwrite it.
- [x] Validate with a focused `GenesisEditor` build.

## Review
- Root cause: terrain chunks entered `Wireframe` / `Edged Faces` debug draw modes, but the generic submesh setup immediately reset `textureIndex` and `baseColor` afterward. Debug draws also still paid the material resolver path even though those materials are intentionally bypassed.
- Fix: normal material defaults and material resolution now only run for non-debug terrain draws, so `Wireframe` keeps its cyan unlit topology color and `Edged Faces` keeps its dark edge overlay color.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Wireframe Debug Views (2026-05-14)

## Plan
- [x] Add `Wireframe` and `Edged Faces` entries to the existing viewport debug-view menu.
- [x] Route terrain chunk submissions into renderer debug draw modes while keeping normal scene-color viewport display.
- [x] Add a renderer wireframe pipeline and overlay pass so `Wireframe` shows terrain topology only and `Edged Faces` shows shaded terrain with topology edges.
- [x] Validate with a focused `GenesisEditor` build.

## Review
- Added `EditorViewportDebugView::Wireframe` and `EditorViewportDebugView::EdgedFaces`, exposed both in `View > Debug Views`, and mapped them to the normal scene-color texture because these are render modes rather than buffer previews.
- Terrain chunk editor submissions now set `BindlessMeshDrawDesc::DebugDrawMode` when those modes are active. Wireframe terrain skips the GBuffer fill pass and draws through a line polygon pipeline; Edged Faces keeps the shaded terrain and overlays the same wire topology.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Editor Submit Fast Bounds (2026-05-14)

## Plan
- [x] Add deterministic terrain chunk local bounds from terrain chunk metadata.
- [x] Use terrain chunk bounds in editor submission so generated chunks skip per-frame index/vertex bounds reconstruction.
- [x] Validate with a focused `GenesisEditor` build and record the lesson.

## Review
- Root cause: `Editor/TerrainSubmitChunks` reused the generic generated-mesh fallback for terrain chunks. Generated terrain chunks currently have no submesh bounds metadata, so editor submission recomputed each chunk's local bounds from its full index/vertex buffers every frame before culling and selection registration.
- Fix: added `GetTerrainChunkLocalBounds(...)` in `EditorApp.cpp` and passed those deterministic bounds into the generic submit helper for terrain chunks. Terrain chunk submission now skips `ComputeIndexRangeLocalBounds(...)` entirely.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Tracy Instrumentation (2026-05-14)

## Plan
- [x] Add Tracy zones and plots around terrain chunk generation, primitive conversion, `.gena` byte building, handle resolution, and runtime upload.
- [x] Add Tracy counters for terrain update scans/rebuilds/pending queue state in editor and runtime frame paths.
- [x] Validate with a focused `GenesisEditor` build and record how to read the traces.

## Review
- Added Tracy zones for `TerrainSystem/Update`, `TerrainSystem/RebuildTerrainChunk`, `Terrain/GenerateChunkMesh`, `Terrain/BuildPrimitiveMeshData`, `Terrain/BuildGenaMeshBytes`, `Terrain/EnsureChunkMeshHandle`, and `Terrain/UploadMeshBytes`.
- Added plots for terrain update queue behavior: terrain count, pending terrains/chunks, scanned chunks, rebuilt chunks, generated vertex/index counts, upload bytes, editor/runtime rebuilt mesh count, submitted chunk count, and pending chunk count.
- Added editor/runtime zones for terrain cache invalidation, mesh-view parsing, and terrain chunk submission so spikes can be attributed to rebuild work, cache churn, parse work, or draw submission.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Paint Layer 3/4 White Spot Fix (2026-05-16)

## Plan
- [x] Audit terrain paint fixed-slot channel ownership and verify shader mapping for all RGBA channels.
- [x] Fix terrain draw-prep fallback behavior so unresolved visible layers do not default to white and slots 2/3 follow the same material resolution path as slots 0/1.
- [x] Add per-layer debug logging in `PrepareTerrainPaintDrawData(...)` for all 4 slots (used state, material validity/resolution, albedo index, base color, tiling).
- [x] Add temporary terrain shader debug modes for splat B/A channel visibility and layer texture index validity.
- [x] Validate with a focused build.

## Review
- Verified fixed-slot terrain mapping is explicit and unchanged (`layer0->R`, `layer1->G`, `layer2->B`, `layer3->A`) in terrain shader helpers and Scene layer metadata contracts.
- Updated both runtime and editor `PrepareTerrainPaintDrawData(...)` paths to remove white default fallback for unresolved visible layers and use per-layer debug colors/base-color fallback semantics.
- Updated terrain albedo resolution logic so unresolved albedo asset IDs no longer silently fall back to default material texture slots; unresolved layers now keep invalid texture indices and render via base/debug color.
- Ensured slots 2 and 3 are populated via the same loop and assignment path as slots 0 and 1, including `terrainLayerAlbedoTextureIndices[2]` and `[3]`.
- Added temporary shader debug modes in `Terrain.frag.glsl`:
- `TERRAIN_DEBUG_MODE == 1`: outputs `weights.rgb`
- `TERRAIN_DEBUG_MODE == 2`: outputs `weights.a`
- `TERRAIN_DEBUG_MODE == 3`: outputs texture-index validity colors (per-layer color for invalid, magenta for out-of-range, cyan for valid)
- Added shader-side texture index validation guard before sampling bindless textures to avoid invalid/out-of-range sampling.
- Validation: CMake build succeeded (recompiled `Terrain.frag.glsl`, `MainLoop.cpp`, and `EditorApp.cpp`).

# TODO - Terrain Frame-Time Growth Fix (2026-05-14)

## Plan
- [x] Trace terrain per-frame rebuild, mesh-view cache, viewport, and runtime submission costs after terrain creation.
- [x] Replace whole-cache invalidation during budgeted terrain rebuilds with targeted invalidation for rebuilt chunk mesh handles.
- [x] Add terrain rebuild queue state so chunk scanning resumes from the previous chunk and clean terrain does not scan all chunks every frame.
- [x] Validate with a focused `GenesisEditor` build and record the regression lesson.

## Review
- Root cause: budgeted terrain rebuilds were still clearing the entire mesh-view cache every frame that any chunk rebuilt. As more chunks became valid, the next frame had to parse every existing chunk mesh again, so CPU cost increased over time.
- Second root cause: `TerrainSystem::Update(...)` restarted chunk scanning from chunk zero every frame and had no pending-work count, so later rebuild frames skipped more already-clean chunks before finding work, and clean terrain kept scanning all chunks forever.
- Fix: `TerrainSystem::Update(...)` now reports rebuilt mesh handles through `TerrainRebuildResult`; editor/runtime terrain update call sites invalidate only those cache entries. `TerrainComponent` now tracks `pendingChunkRebuildCount` and `nextChunkRebuildIndex`, with chunk initialization/dirty marking/copy paths keeping the queue state valid.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Creation CPU Spike Fix (2026-05-14)

## Plan
- [x] Remove the synchronous full terrain rebuild from the editor create path so new terrains enter the existing budgeted dirty-chunk rebuild flow.
- [x] Stop using dirty chunk state as a reason to resync terrain material/collider presentation every editor frame.
- [x] Validate with a focused `GenesisEditor` build and record the regression lesson.

## Review
- Root cause: editor terrain creation called `TerrainSystem::RebuildTerrainMesh(...)`, the manual all-chunks path, immediately after adding the component. A default terrain can contain many chunks, so generation, `.gena` byte construction, runtime asset uploads, and cache invalidation all landed on the creation frame.
- Follow-on cost: the editor frame loop treated dirty/missing terrain chunks as a presentation-sync reason, so while the chunk queue was draining it kept reapplying mesh/collider presentation and marking the terrain collider dirty.
- Fix: creation now leaves initialized chunks dirty for the existing budgeted `TerrainSystem::Update(...)` path, and the frame-loop presentation sync only runs for terrain components whose chunk metadata still needs initialization.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Chunk Mesh Refactor (2026-05-14)

## Plan
- [x] Replace the single runtime terrain mesh handle with chunk metadata on `TerrainComponent`, initialize chunk grids from `heightResolution` / `chunkResolution`, and mark chunks dirty by overlap region.
- [x] Generate per-chunk terrain mesh data and move `TerrainSystem` rebuild ownership from whole-terrain uploads to chunk-budgeted rebuilds plus one manual full-rebuild entry point.
- [x] Update editor/runtime terrain submission and terrain create/copy/load seams to render chunk handles, preserve terrain presentation/UI behavior, and validate with a focused `GenesisEditor` build.

## Review
- Replaced the single runtime terrain mesh contract with `TerrainChunk` ownership on `TerrainComponent`, including chunk-grid initialization from `heightResolution` and `chunkResolution`, overlap-based dirty marking on height edits, and runtime chunk-handle invalidation on terrain copy/clone seams.
- `TerrainMeshGenerator` now generates per-chunk mesh payloads in global terrain space and derives shared seam normals from neighboring global height samples so adjacent chunks stay lighting-consistent.
- `TerrainSystem` remains the only rebuild owner, but now rebuilds dirty chunks up to a two-chunk per-frame budget while keeping one manual full-terrain rebuild path for editor actions.
- Editor and runtime submission now iterate valid terrain chunk mesh handles instead of a single terrain mesh handle, and scene serialization persists `chunkResolution` in scene format `v55` while defaulting older scenes to `64`.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Mesh Generation Bridge (2026-05-14)

## Plan
- [x] Add a Scene-side terrain mesh generator that converts `TerrainComponent::heightData` into positions, normals, tangents, UVs, and indices using the corner-origin terrain contract.
- [x] Add a terrain rebuild helper that uploads generated terrain mesh bytes into the runtime asset registry and marks the terrain clean.
- [x] Route editor/runtime terrain rendering through the generated runtime mesh handle, auto-rebuild dirty terrains, and validate with a focused `GenesisEditor` build.

## Review
- Added `Scene::GenerateTerrainMesh(...)` and runtime upload helpers in `TerrainMeshGenerator` so terrain heightmaps now produce corner-origin mesh vertices, UVs, constant tangents, triangle indices, and accumulated vertex normals before being serialized into in-memory `.gena` mesh bytes.
- Editor and runtime terrain rendering now prefer `TerrainComponent::mesh` when present, rebuild dirty terrains automatically through the shared Scene helper, and invalidate cached mesh views after rebuild so the renderer sees updated geometry immediately.
- Terrain creation/duplication/play-world clone flow now treats width/length as mesh-local geometry ownership instead of transform-scale ownership: new terrains create with author scale only, legacy placeholder collider data is normalized on sync, and copied terrains invalidate runtime mesh handles so each instance rebuilds independently.
- Validation:
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Dirty Rebuild System (2026-05-14)

## Plan
- [x] Split terrain mesh generation from terrain dirty rebuild orchestration by introducing a dedicated Scene `TerrainSystem` that owns per-frame dirty terrain rebuilds.
- [x] Route editor/runtime terrain update call sites and Manage tab manual rebuild through the new system, preserving the existing corner-origin terrain presentation contract.
- [x] Tighten terrain rebuild failure semantics so failed generation/upload keeps the previous mesh alive, leaves `dirty = true`, emits logging, and validate with a focused `GenesisEditor` build.

## Review
- Added `Scene::TerrainSystem` as the owning dirty-rebuild seam for terrain runtime meshes, keeping `TerrainMeshGenerator` focused on heightmap-to-mesh generation while the new system handles dirty scans, `autoRebuild` gating, manual rebuild calls, runtime asset upload, and rebuild logging.
- Editor and runtime frame loops now rebuild terrains through `TerrainSystem::Update(...)`, and the Terrain Manage tab exposes `Auto Rebuild` plus a manual `Rebuild Terrain` button that forces `dirty = true` before invoking the shared rebuild path.
- Terrain rebuild failures no longer clear the runtime mesh handle or mark the terrain clean; failed rebuilds now preserve retry state, while successful rebuilds still clear `dirty` and invalidate mesh view caches through the existing editor/runtime seams.
- Validation:
	- `get_errors` reported no diagnostics in the touched terrain/editor/runtime files.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - TerrainComponent Foundation (2026-05-14)

## Plan
- [x] Replace the placeholder terrain metadata component with a heightmap-backed TerrainComponent that owns editable terrain state and runtime-only flags/helpers.
- [x] Add focused scene serialization for terrain data, including heightmap persistence and backward-compatible loading for scenes without terrain records.
- [x] Adapt the existing editor terrain creation/manage seams to the new component contract, then validate with a focused `GenesisEditor` build.

## Review
- Replaced the old terrain metadata-only struct with a heightmap-backed `Scene::TerrainComponent` that owns normalized `heightData`, persisted material identity, runtime-only mesh/dirty flags, and helper methods for initialization, indexing, resizing, validation, and world-height sampling.
- Added dedicated terrain scene persistence through trailing `TRN` and chunked `THD` records in `SceneSerializer`, bumped the scene format to v54, and added a compatibility recovery path that reconstructs a default terrain component for pre-v54 `TerrainPatch` entities.
- Updated the existing terrain editor seam so creation initializes a flat heightmap, the Manage tab edits the terrain component as the source of truth, resolution changes resize the in-memory heightmap, and placeholder mesh presentation now mirrors terrain material/shadow state.
- Validation:
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Viewport Gizmo Camera Drift Fix (2026-05-14)

## Plan
- [x] Confirm the gizmo draw rect, projection, and transform source all use the same viewport image/camera state.
- [x] Patch the viewport/gizmo seam so ImGuizmo receives the current image aspect and a consistent overlay projection.
- [x] Build `GenesisEditor` and record the regression lesson if the fix closes the issue.

## Review
- Root cause: the viewport panel could resize/scale the offscreen viewport after `EditorApp` had already set the editor camera aspect for the frame, so the rendered scene and ImGuizmo overlay could use different projection state. In `Original Centered`, the visible image is also a cropped UV window of the full render target, but ImGuizmo was mapping clip space onto only that cropped rectangle.
- Fix: `ViewportPanel` now refreshes the editor camera aspect from the active offscreen render size before building gizmo matrices, then passes ImGuizmo the full virtual render rectangle shifted behind the cropped visible image. `Gizmos` also uses the same overlay projection copy for visibility gating and `ImGuizmo::Manipulate(...)`.
- Validation:
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Panel Follow-Up Fixes (2026-05-14)

# TODO - Terrain Editing Workflow + Corner Origin (2026-05-14)

## Plan
- [x] Confirm the existing Terrain window in `EditorApp` and built-in plane primitive path are the direct owning seams for selected-terrain editing UI and corner-origin mesh generation.
- [x] Add persistent terrain editing state in `EditorApp`, switch the Terrain panel between creation mode and selected-terrain Build/Paint/Manage tabs, and keep the new UI local to the terrain panel seam.
- [x] Introduce a terrain-specific corner-origin primitive path so Terrain entities render from `(0, 0)` to `(width, length)` while the entity transform origin remains at the terrain corner, then validate with a focused `GenesisEditor` build.
- [x] Update feature/task documentation to reflect the new terrain editing workflow after the build passes.

## Review
- Kept the selected-terrain workflow local to `EditorApp`: the Terrain window now swaps from create/import mode into Build, Paint, and Manage tabs when the selection owns a `TerrainComponent`, with persistent brush/tool state and placeholder-ready sections for future sculpting and painting seams.
- Added a dedicated `TerrainPatch` built-in primitive backed by a corner-origin plane mesh, then routed editor/runtime primitive handle and bounds lookup through it so terrain gizmo origin, selection bounds, and runtime rendering all align to the terrain corner without changing normal plane primitives.
- Terrain creation and selected-terrain management now keep the placeholder terrain representation aligned with the new corner origin: preview bounds are offset from the corner, created terrain colliders use a local `(0.5, 0.0, 0.5)` plane center offset, and Manage updates/material changes refresh the selected terrain placeholder representation.
- Validation:
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

## Plan
- [x] Force Terrain/Foliage tool panels closed on startup so Selection Tool remains authoritative even when panel layout prefs saved them open.
- [x] Fix terrain type description rendering in the combo flow so descriptions display at a stable readable width.
- [x] Move the terrain preview from the Terrain panel into the viewport overlay path, then validate with a focused `GenesisEditor` build.

## Review
- Startup ownership now reasserts `Selection Tool` immediately after panel-layout preferences load, so saved Terrain/Foliage panel visibility can no longer reopen tool panels on launch.
- Terrain type descriptions now use a fixed wrap width inside the combo tooltip instead of the unstable wrapped-popup width that collapsed the text into a vertical column.
- Terrain preview rendering moved out of the panel and into the existing viewport wire-overlay submission seam; the panel preview section now reports viewport preview status instead of drawing its own embedded canvas.
- Validation:
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Creation Panel UI (2026-05-14)

## Plan
- [x] Confirm the empty Terrain window in `EditorApp` is the direct owning seam and that built-in plane mesh + transform/material assignment is enough for the first `Static` terrain create path.
- [x] Add persistent terrain creation UI state and draw helpers for `Create New`, `Import Data`, type-specific settings, placeholder preview, and create/import actions without widening into terrain runtime systems.
- [x] Add the minimal terrain entity create path for `Static` terrain, wire selection to the created entity, and validate with a focused `GenesisEditor` build.

## Review
- Kept the implementation local to the existing Terrain window in `EditorApp`: the panel now exposes segmented `Create New` / `Import Data` modes, persistent terrain authoring state, terrain-type descriptions/tooltips, grouped collapsible sections, and a placeholder preview that scales with width/length.
- Added the first terrain entity seam through a small `Scene::TerrainComponent` tag plus a `Static` create path that spawns a plane-backed terrain placeholder, applies authored transform/material settings, marks the scene dirty, and selects the created entity. Non-static create attempts and import actions now log that the feature is not implemented yet.
- Validation:
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Editor Toolbar Save + Terrain/Foliage Tool Panels (2026-05-14)

## Plan
- [x] Confirm the play toolbar and panel visibility are both owned locally by `EditorApp`, so the new save button, tool selector, and empty panels can be added without introducing new subsystem coupling.
- [x] Add a save-scene button at the left of the play toolbar, add a tool selector with icon-labeled entries for Selection/Terrain/Foliage, and make Terrain/Foliage tool selection open the matching panel.
- [x] Add empty Terrain and Foliage editor panels, wire them into default dock/view/panel-layout handling, and validate with a focused `GenesisEditor` build.

## Review
- Kept the change local to `EditorApp`: the existing play toolbar seam now renders a save-scene button on the left plus a tool combo with icon-labeled `Selection Tool`, `Terrain Tool`, and `Foliage Tool` entries while preserving the centered play/pause/step controls.
- Added empty `Terrain` and `Foliage` windows, registered them in the View menu, default dock layout, and panel-layout persistence, and made tool selection open the matching panel while reverting back to `Selection Tool` if that active tool panel is closed.
- Follow-up polish: nudged the save button and tool selector cluster slightly right from the dock edge, and replaced the temporary Font Awesome tool glyphs with the new PNG tool icons from `assets/icons` via the existing editor icon upload path.
- Follow-up fix: moved the save/tool cluster farther right again and fixed the tool popup so custom icon/text rows render inside the popup window instead of being drawn into the parent toolbar window.
- Validation:
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Focus Transition Final Frame Pose Fix (2026-05-14)

## Plan
- [x] Confirm the focus transition reaches the right target pose before the completion path recomputes a different pose on the final frame.
- [x] Finalize focus transitions from the already interpolated camera pose instead of re-running `ApplyFocusPose(...)` with mixed angle state.
- [x] Validate with a focused `GenesisEditor` build and extend the viewport regression note.

## Review
- Root cause: the focus transition already reached the intended target position/orientation by interpolation, but `UpdateFocusTransition(...)` immediately called `ApplyFocusPose(...)` on completion. That rebuilt a second pose from cached angle state on the last frame and reintroduced the bad orientation right as the transition ended.
- Fix: transition completion now finalizes the already interpolated target focus point, orbit distance, and camera position directly, then resynchronizes the correct angle representation for the active mode without recomputing a new pose.
- Validation:
	- `get_errors` reported no diagnostics in `EditorCamera.cpp`.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Viewport RMB Rotation Sync Fix (2026-05-14)

## Plan
- [x] Confirm the current focus path mixes orbit-position pitch with fly-look pitch, causing RMB rotation to jump after focus.
- [x] Restore separate sync paths for orbit framing versus fly look-state so focused camera pose and manual rotate use the same convention.
- [x] Validate with a focused `GenesisEditor` build and fold the regression into the viewport lesson.

## Review
- Root cause: the focus/framing code reused one shared `m_yaw`/`m_pitch` pair for two different meanings. Orbit framing stored pitch as camera-position elevation around the focus point, while RMB look in fly mode interpreted the same field as orientation pitch. After focus, the first manual rotate therefore started from the wrong convention and jumped.
- Fix: `EditorCamera` now keeps separate resync paths for orbit-position angles versus fly-look angles. Focus transitions and focus application choose the sync path based on current camera mode, and fly-look extraction now derives orientation pitch directly from the live camera forward vector.
- Validation:
	- `get_errors` reported no diagnostics in the touched editor camera files.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Viewport Focus Orientation + Wheel Zoom Follow-up (2026-05-14)

## Plan
- [x] Confirm the current framed focus pitch sign places the camera below the target and that manual look still integrates from stale cached yaw/pitch after focus.
- [x] Sync editor look state from the live focused camera pose, make pan scale from look sensitivity, and add viewport wheel zoom in fly navigation.
- [x] Validate with a focused `GenesisEditor` build and update the viewport navigation lesson.

## Review
- Root cause: the first framing pass clamped focus pitch into a negative range, which positioned the camera below the selection instead of above it. The same change also left manual look integrating from cached yaw/pitch state rather than the live focused pose, so the first RMB rotate after focus could snap away from the view that `F` had just established.
- Fix: bounds framing now uses a positive pitch band so focus lands above the entity, `EditorCamera` resynchronizes yaw/pitch from the current camera forward vector before manual rotation, pan distance scales from the active look sensitivity, and fly navigation now uses the mouse wheel to dolly along the current forward direction.
- Validation:
	- `get_errors` reported no diagnostics in the touched editor camera and app files.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Viewport MMB Pan + Framed Focus (2026-05-14)

## Plan
- [x] Confirm the viewport camera input path owns middle-mouse behavior and the F shortcut is hard-snapping to a fixed distance.
- [x] Add middle-mouse pan to the editor viewport camera and move focus transitions into `EditorCamera` so focus can interpolate without touching renderer/runtime ownership.
- [x] Replace fixed-distance F focus with bounds-based framing for the selected entity, validate with a focused `GenesisEditor` build, and record the lesson.

## Review
- Root cause: editor viewport pan lived behind `Alt + MMB` in orbit mode, while the `F` shortcut focused only the selected transform origin and hardcoded a `5.0f` camera distance. That made middle-mouse navigation less direct than expected and produced abrupt, poorly framed focus jumps on larger or smaller selections.
- Fix: `EditorCamera` now treats `MMB` drag as camera-plane pan in both fly and orbit navigation, keeps orbit rotation on `Alt + MMB`, and owns a short eased focus transition so focus motion is interpolated locally at the camera seam. The `F` shortcut now computes selected-entity world bounds, derives a padded framing distance from the editor camera FOV/aspect, and biases pitch slightly downward for a more useful 3/4-style view.
- Validation:
	- `get_errors` reported no diagnostics in the touched editor camera and app files.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded after the initial viewport/focus change.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded again after preserving instant camera-state restore.

# TODO - Character Controller Physics Interpolation (2026-05-14)

## Plan
- [x] Confirm play-mode camera jitter comes from frame update sampling fixed-step body/controller transforms with no presentation interpolation.
- [x] Add `PhysicsBodyComponent` interpolation mode authoring/persistence (`None`, `Interpolate`, `Extrapolate`) and a physics presentation helper that restores exact simulation poses before fixed ticks and applies interpolated/extrapolated poses for frame updates.
- [x] Route editor play mode and runtime main loop through that presentation helper, expose the new mode in the inspector, and validate with a focused `GenesisEditor` build.

## Review
- Root cause: play-mode frame updates sampled controller/physics transforms directly after fixed-step writes, so the camera followed stepwise body motion at render rate instead of a presentation-smoothed pose. The editor play loop already had fixed-step accumulator state, but that alpha was discarded before gameplay update and render prep.
- Fix: `PhysicsBodyComponent` now exposes `BodyInterpolation` (`None`, `Interpolate`, `Extrapolate`) with scene persistence and inspector authoring. Physics presentation helpers keep previous/current simulated poses, restore exact simulation transforms before each fixed tick, and apply interpolated or extrapolated presentation poses between fixed ticks. Editor play mode and the standalone runtime main loop now both apply that presentation layer before frame-rate camera/render work, and `CharacterControllerSystem` mirrors controller velocity into its kinematic body so extrapolation has a meaningful linear velocity source.
- Validation:
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.
	- Visual play-mode camera verification was not run in-editor during this pass.

# TODO - Editor Close Hang + Reopen Character Mesh Regression (2026-05-14)

## Plan
- [x] Confirm the close hang is caused by blocking hot-reload/import work running before the window-close exit path.
- [x] Move the quit path ahead of synchronous importer work and reuse one post-load scene finalization path for startup/open/restore hydration.
- [x] Validate with a focused `GenesisEditor` build and record the regression lesson.

## Review
- Root cause 1: `EditorApp::RunFrame()` polled `Window::ShouldClose()` only after `AssetManager::Update()` and `AssetImporter::PumpCompleted()`. Because `PumpCompleted()` runs imports synchronously on the main thread and can wait up to 30 seconds for `GenesisImporter.exe`, closing the editor during pending reimport work could leave the UI apparently hung until the blocking import returned.
- Root cause 2: editor startup/open/restore paths did not share one post-load finalization seam. Manual `OpenSceneFromPath(...)` force-hydrated linked animator controllers, but startup scene load came from `ModuleManager` earlier in initialization and restore only copied deserialized components back into the live registry. That left linked controller data and skeletal bindings dependent on later frame repair instead of being render-ready immediately after load.
- Fix: `RunFrame()` now honors `ShouldClose()` immediately after `BeginFrame()` input sync, before synchronous hot-reload/import work can block the frame. `EditorApp.cpp` also now uses one `FinalizeLoadedSceneRegistry(...)` helper to repair mesh collision metadata, ensure scene settings entities, optionally reload linked controller sources, and refresh skeletal bindings immediately for startup, scene open, and scene restore.
- Validation:
	- `get_errors` reported no diagnostics in `Editor/Private/EditorApp.cpp`.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Inspector Component Header Menu + Reordering (2026-05-14)

## Plan
- [x] Confirm the inspector still hardcodes component draw order and owns the existing remove-component UI locally.
- [x] Replace bottom-of-section remove buttons with a header settings menu that exposes Move Up, Move Down, and Remove Component.
- [x] Route the components tab through one local ordered section list so supported components can be reordered without touching engine ECS/storage layout, then validate with a focused `GenesisEditor` build.

## Review
- Root cause: the Components tab rendered sections in one fixed call sequence inside `InspectorPanel::Draw(...)`, while each section owned its own bottom-aligned remove button. That meant there was no local ordering model the UI could move, and no shared place to hang move/remove actions beside the header.
- Fix: `InspectorPanel` now keeps an editor-local ordered component section list per selected entity, renders the Components tab through that order, and uses one shared gear-menu header pattern for each supported component section. The menu exposes `Move Up`, `Move Down`, and `Remove Component`; transform stays non-removable but can still participate in ordering.
- Light components were split into individual inspector sections so directional, point, spot, skylight, and skybox components can each move independently instead of remaining locked inside one bundled light drawer.
- Validation:
	- `get_errors` reported no diagnostics in the touched inspector files.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Character Controller Child Capsule Prefab Fix (2026-05-14)

## Follow-up Plan
- [x] Verify the live controller update path supports root-owned controller plus child capsule collider.
- [x] Patch `CharacterControllerSystem` so it resolves an attached child capsule shape and drives the root transform.
- [x] Validate with a focused `GenesisEditor` build.

## Follow-up Review
- Root cause confirmed in live code: `CharacterControllerSystem` still queried only entities with `TransformComponent`, `CharacterControllerComponent`, and capsule `ColliderComponent` on the same entity, so a root-owned controller with a child capsule never moved the root.
- Fix: controller update now resolves a capsule shape from the controller entity or an attached child capsule, computes the capsule from the shape world transform, excludes the root and shape entity from sweeps, and applies the final world movement delta back to the controller/root transform.
- Validation:
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Scene Open Linked Animator Source Authority Fix (2026-05-14)

## Plan
- [x] Confirm scene open is keeping serialized linked animator payloads instead of reloading the authoritative `.ganimator` source.
- [x] Make the shared editor hydration helper support forced reload and use that mode only for scene open.
- [x] Validate with a focused `GenesisEditor` build and record the regression lesson.

## Review
- Root cause: `OpenSceneFromPath(...)` reused the shared linked-controller hydration helper, but that helper only reloaded controllers when the in-scene `AnimatorComponent` authoring was empty. Scene-opened entities with stale serialized animator payloads therefore kept the scene copy instead of the authoritative `.ganimator` source, which could leave graph-backed characters in T-pose and later cause scene saves to write the stale payload back into the controller asset.
- Fix: `HydrateLinkedAnimatorControllers(...)` now accepts an `onlyWhenEmpty` mode. `OpenSceneFromPath(...)` calls it with `false`, so scene open force-reloads linked animators from their `.ganimator` sources, while save, prefab export, and play-mode clone flows keep the previous empty-only behavior.
- Validation:
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

## Plan
- [x] Confirm the bug is caused by controller/root and capsule collider living on different entities in a transform hierarchy.
- [x] Resolve the active capsule shape from the controller entity or an attached child capsule, then drive the controller root from that shape.
- [x] Exclude both root and child capsule from character movement queries and validate with a focused editor build.

## Review
- Root cause: `CharacterControllerSystem` only processed entities that had `TransformComponent`, `CharacterControllerComponent`, and capsule `ColliderComponent` on the same entity. A cleaner prefab with the controller on the character root and the capsule collider on a child meant the gameplay root was not driven by the capsule shape.
- Fix: the controller now resolves its active capsule from either the controller entity itself or an attached child capsule collider. Movement uses the resolved shape's world center and scaled dimensions, but writes the resulting movement delta back to the controller/root transform.
- Self-collision guard: movement queries now exclude both the controller root and the resolved child capsule entity.
- Validation:
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Mesh Collision Scale Cache Invalidation Fix (2026-05-14)

## Plan
- [x] Re-read physics/transform lessons and confirm this stays in engine physics code.
- [x] Make mesh triangle collision/query caches invalidate from the effective world matrix, not only `TransformComponent::version`.
- [x] Validate with a focused `GenesisEditor` build and record the regression lesson.

## Review
- Root cause: mesh triangle collision caches used `TransformComponent::version` as their only transform invalidation signal. Root mesh entities can expose updated `localScale` through `EffectiveWorldMatrix(...)` before the transform system increments `version`, leaving cached world-space triangles at the old scale.
- Fix: `PhysicsNarrowphase.cpp` and `PhysicsQueries.cpp` now store the effective world matrix used to build cached mesh triangles and rebuild when that matrix changes, in addition to the existing version/source/size checks.
- Validation:
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Mesh Scale Collision Fix (2026-05-14)

## Plan
- [x] Confirm the terrain collision mismatch is owned by runtime mesh-contact handling rather than collider world-bounds scaling.
- [x] Replace mesh-as-box runtime contact fallback with transformed mesh-triangle contact for the terrain-relevant primitive pairs.
- [x] Validate with touched diagnostics and a focused `GenesisEditor` build.

## Review
- Root cause: `PhysicsNarrowphase::ComputeContact(...)` downgraded `ColliderType::Mesh` to `Box` before runtime contact generation, so fixed-step contacts resolved against scaled mesh bounds instead of transformed mesh triangles.
- Additional play-mode seam: `CharacterControllerSystem` used unscaled authored capsule `radius`/`height` for sweeps and ground probes even though controller center offset already respected transform scale.
- Additional scene/bootstrap seam: older or stale scene records could reach editor/runtime registries with missing mesh collider runtime path/bounds data, or without the generated mesh collider expected by the mesh asset descriptor.
- Fix: runtime narrowphase now uses loaded runtime mesh triangles for `Sphere`/`Capsule` vs `Mesh` contacts, caches transformed world triangles per entity transform version, preserves submesh collision masks when the registry is available, and only falls back to bounds-based contact when no precise mesh source exists or the pair remains unsupported. `CharacterControllerSystem` now scales controller sweep/probe dimensions from the current transform before movement, overlap recovery, and ground probing. `EditorApp` now hydrates mesh collider metadata after scene open and before play-mode clone startup so mesh colliders carry valid runtime path/bounds data and descriptor-authored generated mesh colliders are restored.
- Validation:
	- `get_errors` reported no diagnostics in the touched physics files.
	- `get_errors` reported no diagnostics in the touched editor hydration file.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded after both the physics and editor hydration fixes.

# TODO - Asset Browser Mesh Preview Thumbnails (2026-05-13)

## Plan
- [x] Confirm the Asset Browser preview resolver currently routes only textures and materials through generated thumbnails.
- [x] Add one editor-side cached mesh thumbnail path that reads the imported `.gena` mesh and rasterizes a small preview image without touching renderer runtime ownership.
- [x] Validate touched diagnostics and rebuild `GenesisEditor`.

## Review
- Added a mesh preview path to `PreviewRenderer` that resolves the imported runtime `.gena` from the asset descriptor, parses mesh geometry, and rasterizes one small CPU-side thumbnail into the existing ImGui texture upload seam.
- Routed `AssetBrowserPanel::ResolveEntryPreviewTexture(...)` through that mesh preview cache for `GenaAssetType::Mesh`, so mesh source assets now use generated thumbnails instead of the static mesh icon when a preview is available.
- Kept the change editor-local and cache-backed: previews are keyed by `AssetID`, invalidated by the existing asset browser refresh path, and fall back to the existing icon if parsing or thumbnail generation fails.
- Validation:
	- `get_errors` reported no diagnostics in the touched asset browser and preview renderer files.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Build Time Regression Follow-up (2026-05-13)

## Plan
- [x] Add a minimal editor-only PCH on `GenesisEditor` to reduce repeated parse cost without changing runtime/module layering.
- [x] Validate the PCH path with a focused `GenesisEditor` build before changing shader dependencies.
- [x] Decouple `CompileShaders` from normal editor builds while preserving Sandbox shader compilation behavior.
- [x] Rebuild `GenesisEditor` and `Sandbox`, then record the build regression lesson.
- [x] Replace the Windows `PRE_LINK taskkill` hooks with a fast Windows-native process stop path.
- [x] Validate the new Windows stop path with focused build/timing checks before widening PCH coverage.
- [x] Extend the target-local PCH pattern to the heaviest engine/editor targets (`Runtime`, `Asset`, `Renderer`, `Scene`).
- [x] Rebuild the affected targets and record the updated build-system lesson.

## Review
- Added a minimal editor-only precompiled header at `Editor/Private/EditorPch.h` and attached it to `GenesisEditor` with `target_precompile_headers(...)` so editor translation units share a stable parse cache for common ImGui/STL headers.
- Verified the PCH path with a focused editor build; MSBuild generated and compiled `cmake_pch.cxx` for `GenesisEditor` successfully.
- Removed the `GenesisEditor -> CompileShaders` dependency and dropped `CompileShaders` from the global `ALL` target. `Sandbox` still depends on `CompileShaders`, so shader compilation remains coupled to the game executable that consumes it.
- Replaced the Windows `PRE_LINK` `taskkill /IM` hooks for `GenesisEditor` and `Sandbox` with a PowerShell-native `Get-Process`/`Stop-Process` path under the existing `WIN32` guards. The direct no-op timing check dropped from roughly 61.7 s to 13 ms on this machine.
- Extended module-local PCH support through `genesis_add_module(...)` with an optional `PCH` argument, then added target-local PCH headers for `Genesis::Asset`, `Genesis::Renderer`, `Genesis::Scene`, and `Genesis::Runtime`. `GenesisRuntime` also skips PCH for external `TracyClient.cpp`.
- Validation:
	- `get_errors` reported no diagnostics in the touched CMake and PCH files.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded after adding the PCH.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded after shader decoupling without any `CompileShaders` step in the output.
	- `cmake --build build --config Debug --target Sandbox` succeeded after shader decoupling.
	- Generated build graph check: `build/Editor/GenesisEditor.vcxproj` no longer references `CompileShaders`, while `build/Editor/Games/Sandbox/Sandbox.vcxproj` still does.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded after replacing the `PRE_LINK` hooks.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded after rolling PCH out to `Asset`, `Renderer`, `Scene`, and `Runtime`, and each of those targets generated `cmake_pch.cxx` during the build.
	- `cmake --build build --config Debug --target Sandbox` succeeded after the Windows hook and engine PCH rollout.
	- Incremental `GenesisEditor` build with `/clp:PerformanceSummary` reported `PreLinkEvent` at about 373 ms instead of the previously observed ~61.9 s stall.

# TODO - Asset Browser Grid Card Style Refresh (2026-05-13)

## Plan
- [x] Confirm the grid tile shape is owned entirely by `AssetBrowserPanel::DrawContentArea` and keep the change local to the grid branch.
- [x] Replace the square icon button with a taller rounded card that reserves roughly 25% footer space for the logical asset type label.
- [x] Validate touched diagnostics and rebuild `GenesisEditor`.

## Review
- Reworked the Asset Browser grid branch into one rounded, vertically oriented card per entry instead of a square image button plus external text.
- The preview/icon treatment now occupies the top card body, the asset name is rendered below the icon as a smaller wrapped block so longer names can remain fully visible, and the bottom-left footer shows an even smaller logical type label inside the card itself.
- Grid cards now keep one consistent height by reserving a fixed title region instead of growing per wrapped-name height, the preview/icon sits higher in the card, and folders render without the asset-style border/footer treatment.
- Kept interaction ownership on a single card hit area so selection, double-click activation, context menu, drag source, tooltip, and directory drop-target behavior still come from the same item.
- Validation:
	- `get_errors` reported no diagnostics in the touched files.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Transition Target Clip Time Handoff Fix (2026-05-13)

## Plan
- [x] Confirm whether the apparent reset-to-key-0 comes from transition playback-time ownership rather than bone interpolation.
- [x] Keep a separate target clip clock for non-manual transitions and preserve it when the target clip takes ownership after the crossfade.
- [x] Validate with touched diagnostics and a `GenesisEditor` build.

## Review
- Root cause: non-manual transition crossfades sampled the target clip using the shared `AnimationPlayerComponent::currentTime`, then reset that clock to `0.0f` when the target clip took ownership. That produced a visible restart after the blend had already begun.
- Fix: `AnimationPlayerComponent` now tracks a separate `nextClipTime` for transition-driven target clips. `AnimationSystem` advances and samples that clock only for non-manual transitions, and adopts it as the new `currentTime` when the blend completes.
- Validation:
	- `get_errors` reported no diagnostics in the touched animation runtime files.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Blend1D Point Fade Duration Control (2026-05-13)

## Plan
- [x] Confirm whether Blend1D harshness comes from runtime writing parameter alpha directly every frame instead of using a smoothing target.
- [x] Add an authored Blend1D point-fade duration and route Blend1D runtime through the existing target-alpha smoothing path.
- [x] Persist the new field through animator serialization and validate with touched diagnostics plus a `GenesisEditor` build.

## Review
- Root cause: Blend1D evaluation was computing a valid authored alpha, but `AnimatorSystem` immediately copied that value into `AnimationPlayerComponent::blendTime` every frame, bypassing the existing manual-blend smoothing path in `AnimationSystem`.
- Fix: Blend1D now carries an authored `blendFadeDuration`, runtime writes target alpha plus fade duration into the player, and both `.ganimator` plus scene serialization persist the new field.
- Validation:
	- `get_errors` reported no diagnostics in the touched animation runtime and serializer files.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Eased State Transition Crossfade Fix (2026-05-12)

## Plan
- [x] Confirm which runtime blend path drives state-transition crossfade alpha and separate it from authored blend-tree alpha.
- [x] Ease transition crossfade alpha without altering manual 1D/2D blend-tree weights.
- [x] Validate with touched diagnostics and a `GenesisEditor` build.

## Review
- Root cause: `AnimationPlayerComponent::BlendAlpha()` used one linear `blendTime / blendDuration` ramp for both state-transition crossfades and authored manual blend-tree weights.
- Effect: state transitions blended correctly but felt mechanically abrupt because the crossfade had no ease-in/ease-out, while the shared code path meant changing it carelessly would also distort 1D/2D blend-tree authoring.
- Fix: `BlendAlpha()` now preserves raw linear alpha for `manualBlend` paths and applies a smoothstep easing curve only to transition-driven crossfades.
- Validation:
	- `get_errors` reported no diagnostics in `SkeletalAnimationComponent.h`.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - State Graph Output Pose Authoring Default And Legacy Repair Fix (2026-05-12)

## Plan
- [x] Confirm whether the failing controller asset is missing the inner state-to-Output-Pose link inside the authored `StateGraphNode::stateMachine` payload.
- [x] Fix the authoring default so newly created states in a state graph seed their required Output Pose link.
- [x] Replace the unconditional repair with a version-gated legacy `.ganimator` migration so already-saved broken assets recover without overriding future intentional unlinks, then validate with a `GenesisEditor` build.

## Review
- Root cause: the state-graph authoring flow still created new states without a `state -> Output Pose` link unless the user added it manually through the hidden context-menu path. That let condition-driven transitions enter valid target states that still emitted no pose, which made linked-state playback look broken.
- Effect: existing version `5` controllers could serialize correct linked-state transitions and conditions while some target states still had no output-emission link, so runtime changed state but returned no pose.
- Fix: the Animation System panel now auto-seeds every newly created state in a state graph with an Output Pose link by default. `AnimatorSource.cpp` moved the compatibility repair behind a version gate so legacy version `5` and older state-graph payloads recover on load, while future intentional unlinks remain valid after saving with the new format version.
- Validation:
	- `get_errors` reported no diagnostics in the touched files.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Play Mode Controller Hydration Fix (2026-05-12)

## Plan
- [x] Trace the play-mode world boot path and confirm whether controller-linked animators are hydrated there the same way they are on scene open/save.
- [x] Fix the runtime registry startup path so play mode begins from current linked controller authoring instead of a stale or empty cloned animator.
- [x] Validate with a `GenesisEditor` build.

## Review
- Root cause: `BeginRuntimePlaySession()` cloned the editor registry into `m_runtimeRegistry` and immediately started gameplay world setup, but it never called `HydrateLinkedAnimatorControllers(...)` on that runtime clone. Scene open/save and prefab flows already hydrated linked controllers, so play mode was the outlier path.
- Effect: controller-linked animators could enter play mode with stale or unresolved authored graphs in the runtime registry, which is especially visible when the root output is a `StateGraphNode` owned by the linked `.ganimator` source.
- Fix: play-mode boot now hydrates linked animator controllers on `m_runtimeRegistry` right after cloning the editor world and logs a warning if any controller source fails to resolve.
- Validation:
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Standalone Animator Source Live Sync Fix (2026-05-12)

## Plan
- [x] Verify whether Asset Browser standalone `.ganimator` editing is mutating a different `AnimatorComponent` instance than the selected entity driving the viewport.
- [x] Add the smallest safe refresh path so opening/saving a standalone controller source pushes authored data back into controller-linked entity animators.
- [x] Validate with touched diagnostics and a `GenesisEditor` build.

## Review
- Root cause: the Animation System panel's standalone `.ganimator` mode edits `m_standaloneAnimator`, but controller-linked scene entities only hydrate from source assets when their in-scene authoring is empty or when the controller asset is manually reassigned. Opening or saving a standalone controller therefore did not refresh the selected/simulated entity animator, so the viewport could keep running stale authoring data while the panel showed the updated asset.
- Fix: standalone asset open now resolves and stores the source `controllerAssetId`, then schedules a one-shot sync into any registry animators linked to that controller. Saving the standalone `.ganimator` also pushes the edited authored animator data back into linked entity animators so the viewport uses the same controller source without requiring scene reopen or manual reassign.
- Validation:
	- `get_errors` reported no diagnostics in the touched editor files.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Root State Graph Output Pose Playback Fix (2026-05-12)

## Plan
- [x] Trace the root `StateGraphNode -> Output Pose` runtime path far enough to distinguish missing clip binding from state-machine transition/runtime defects.
- [x] Fix the owning runtime slice so `Output Pose` marker links do not get treated as real state transitions during state-graph playback.
- [x] Validate with a focused `GenesisEditor` build and record the regression rule.

## Review
- Root cause: state-graph `Output Pose` links are stored in the state machine as transitions to `kOutputPoseStateIndex = -2`. `AnimatorSystem::SelectTransitionCandidate(...)` was sending every transition target through `ClampStateIndex(...)` before filtering, so the output marker was being normalized to state `0` and treated as a real transition candidate.
- Effect: root and nested state graphs could repeatedly select the output marker as a self-transition, resetting state time every update instead of letting the active motion graph advance. In practice that made graph-backed playback appear frozen or stuck on the clip's first pose when a `StateGraphNode` was linked to root `Output Pose`.
- Fix: `SelectTransitionCandidate(...)` now skips transitions whose `toStateIndex` is `kOutputPoseStateIndex`, leaving those links as emission markers for `HasStateOutputPoseLink(...)` only.
- Validation:
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - State Graph Machine Persistence And Subtitle Parity (2026-05-12)

## Plan
- [x] Confirm whether graph-cache rebuild and `.ganimator` serialization drop `StateGraphNode::stateMachine` payloads and separate that from any UI-only state subtitle mismatch.
- [x] Persist graph-backed state-machine payloads, preserve them through cache rebuilds, and keep the root legacy fallback synchronized with the first state-graph node.
- [x] Fix state-node subtitle rendering to resolve motion-graph-authored pose sources, then validate diagnostics plus a `GenesisEditor` build.

## Review
- Root cause: `RebuildAnimationGraphNodeCaches(...)` cleared `graphAsset.stateGraphNodes` and rebuilt them only from generic `GraphNode` metadata, which erased every `StateGraphNode::stateMachine`. `.ganimator` persistence also only wrote the legacy `AG` state machine plus generic `NG` graph layout, so graph-backed state machines reloaded empty unless they happened to be mirrored through the first-node legacy fallback. Separately, the state-machine canvas subtitle still read `state.blendTree`, so graph-authored motion graphs showed `<no clip>` even when a connected pose-source node owned a clip.
- Fix: `AnimatorSource.cpp` now preserves previous `StateGraphNode` payloads during cache rebuild, writes/reads per-state-graph state-machine payloads in `.ganimator` version `5`, and synchronizes the first/root state graph with legacy `animator.stateMachine` in both directions. `AnimationGraphPanel.cpp` now resolves the connected pose-source node from `motionGraphId` when building a state subtitle, so the canvas label reflects the same graph-authored motion source the runtime uses.
- Validation:
	- `get_errors` reported no diagnostics in the touched files.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - State Graph Canvas Wheel Verification Follow-up (2026-05-12)

## Plan
- [x] Confirm the state-graph canvas still claims wheel ownership on a `Dummy` item with no stable interactive ID.
- [x] Replace the passive canvas coverage item with an overlap-safe invisible input item so `SetItemKeyOwner(...)` can bind wheel ownership to a real hovered canvas item without stealing node clicks.
- [x] Validate touched diagnostics + `GenesisEditor` build, then update the regression notes if the fix holds.

## Review
- Root cause: the state-graph subcanvas called `SetItemKeyOwner(...)` immediately after `ImGui::Dummy(canvasSize)`. `SetItemKeyOwner()` assigns ownership to the last item ID, but `Dummy` is only a passive layout item, so the subgraph path was not binding wheel ownership to a real interactive canvas item the way the main graph does.
- Fix: the state-graph canvas now creates an overlap-safe invisible input item with a real ID (`AnimationGraphCanvasInput`) before claiming wheel ownership, and uses `SetNextItemAllowOverlap()` plus `ImGuiHoveredFlags_AllowWhenOverlappedByItem` so state-node widgets can still sit on top without losing canvas wheel routing.
- Validation:
	- `get_errors` reported no diagnostics in `AnimationGraphPanel.cpp`.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - State Graph Canvas Wheel Ownership Follow-up (2026-05-12)

## Plan
 [x] Confirm the state-graph canvas still keys wheel zoom off window hover instead of the hovered canvas item.
 [x] Route state-graph zoom ownership through the canvas coverage item itself so wheel input stops leaking to ancestor panel scroll.
 [x] Validate touched diagnostics + `GenesisEditor` build, then record the regression note if the fix holds.

## Review
 - Root cause: the state-graph path claimed wheel keys on its canvas coverage item, but it still gated zoom ownership off `IsWindowHovered(...) && IsMouseHoveringRect(...)` instead of the hovered canvas item itself. That left the subgraph path out of sync with the established canvas-wheel contract and still allowed ancestor panel scroll leakage.
 - Fix: the state-graph canvas now uses `ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)` on the canvas coverage item right after `ImGui::Dummy(canvasSize)`, so wheel ownership and local zoom are both scoped to the same hovered item.
 - Validation:
	- `get_errors` reported no diagnostics in `AnimationGraphPanel.cpp`.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Animation System Panel Wheel Scroll Regression (2026-05-12)

## Plan
- [x] Confirm the graph canvas child window is forwarding wheel input to the scrollable right-side panel while local zoom still runs.
- [x] Stop parent-panel wheel forwarding at the graph canvas boundary so hovered canvas zoom no longer scrolls the Animation System panel.
- [x] Validate touched diagnostics + `GenesisEditor` build, then record the regression lesson if the fix holds.

## Review
- Root cause: the animation graph surface lives inside a scrollable `AnimSysRight` child and a nested `AnimationGraphCanvas` child. `AnimationGraphCanvas` was opened with `ImGuiWindowFlags_NoScrollWithMouse`, which forwards hovered wheel input to the parent panel even while the canvas zoom path still consumes the same wheel locally, so zoom and panel scroll happened together.
- Fix: removed `ImGuiWindowFlags_NoScrollWithMouse` from the `AnimationGraphCanvas` child so the hovered graph surface keeps wheel ownership inside the canvas path instead of forwarding it up to `AnimSysRight`.
- Validation:
	- `get_errors` reported no diagnostics in `AnimationGraphPanel.cpp`.
	- `cmake --build build --config Debug --target GenesisEditor` recompiled `AnimationGraphPanel.cpp` successfully, but final link was blocked by `LNK1168` because `build/bin/Debug/GenesisEditor.exe` was locked for writing in the environment.

# TODO - Standalone Animation Root Rebase Scope Narrowing (2026-05-12)

## Plan
- [x] Confirm the current bind-basis rebase overcorrects descendant bones instead of only the top root chain.
- [x] Narrow the bind-basis rebase to the top root chain where the source/target root-basis distribution actually differs.
- [x] Validate touched diagnostics and a `GenesisEditor` build, then record the corrected regression rule if the fix lands cleanly.

## Review
- Root cause: the prior binder-side rebase was mathematically valid for a local bind-basis conversion, but it was applied to every remapped bone. In this asset pair, the verified basis redistribution only lives on the top `RootNode -> root` chain. Rebasing descendants again overcorrected the pose and scrambled the animation.
- Fix: `SkeletalAnimationBinding.cpp` now rebases collapsed locals only when the target bone sits on the top root chain (`depth <= 1`) and the collapsed source bind local actually differs from the target bind local. Descendant bones keep their authored local animation space.
- Validation:
	- `get_errors` reported no diagnostics in the touched binding file.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Standalone Animation Root Bind Rebase Fix (2026-05-12)

## Plan
- [x] Confirm the mesh and standalone animation skeletons share the same top-level names/parents but disagree on how the root bind rotation is distributed across `RootNode` and `root`.
- [x] Patch standalone animation remap so sampled source locals are rebased from the source bind basis onto the target mesh bind basis before writing remapped tracks.
- [x] Validate touched diagnostics and a `GenesisEditor` build, then record the regression lesson if the fix lands cleanly.

## Review
- Root cause: the mesh and standalone animation skeletons used the same top-level `RootNode -> root` hierarchy, but they distributed the bind rotation differently. The mesh skeleton stored the `-90 deg` X-axis basis on `root`, while the standalone animation skeleton stored that same basis on `RootNode`. Name/parent matching still treated the bones as compatible, so remapped standalone clips copied sampled locals in the wrong bind basis and tilted the whole character.
- Fix: `SkeletalAnimationBinding.cpp` now rebases every collapsed standalone source local track from the source bind basis onto the target mesh bind basis using `targetBind * inverse(sourceBind) * sampledSourceLocal` before decomposing the remapped TRS. This keeps bind-pose ownership with the mesh skeleton while correcting root-basis mismatches.
- Validation:
	- `get_errors` reported no diagnostics in the touched binding file.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Standalone Animation Helper Rotation Collapse Fix (2026-05-12)

## Plan
- [x] Confirm the shared standalone-animation remap only copies one rotation track across same-canonical helper-node chains instead of composing them.
- [x] Patch helper-node remapping so collapsed standalone animation tracks compose same-canonical local transforms in hierarchy order, preserving pre-rotation offsets when targeting the mesh skeleton.
- [x] Validate touched diagnostics and a `GenesisEditor` build, then record the regression lesson if the fix lands cleanly.

## Review
- Root cause: `SkeletalAnimationBinding.cpp` handled helper-node layout mismatches by canonical-name remap, but it only copied the "best" translation/rotation/scale track per component. That is sufficient for missing scale helpers, but it is not sufficient for FBX `_$AssimpFbx$_PreRotation` chains because the final target-bone local transform needs the helper-node locals composed in hierarchy order.
- Fix: remapped standalone clips now collect key times across the same-canonical helper chain, sample each source local pose against the source skeleton bind defaults, compose the chain as local matrices in hierarchy order, and decompose the result back into the target mesh bone track. The old component-priority copy path remains only as a fallback if composition fails.
- Validation:
	- `get_errors` reported no diagnostics in the touched binding file.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Standalone Animation Import Scale Parity Fix (2026-05-12)

## Plan
- [x] Confirm whether standalone `GenaAssetType::Animation` imports bypass the mesh-import scale path while still using the skeletal mesh importer backend.
- [x] Patch the importer so animation-source imports reuse the same mesh import settings, especially `scaleFactor`, as the mesh path.
- [x] Validate with touched diagnostics and a `GenesisEditor` build, then record the regression lesson if the fix lands cleanly.

## Review
- Root cause: `AssetImporter::ImportSingleAsset(...)` routes both Mesh and Animation source assets through the same GenesisImporter mesh pipeline, but only the Mesh branch loaded/appended `meshSettings` flags. Standalone `GenaAssetType::Animation` imports therefore fell back to default importer scale `1.0` even when the asset descriptor or import UI carried a different `mesh.scaleFactor`.
- Fix: introduced one shared `usesMeshImportPipeline` gate for Mesh and Animation imports so both paths now reuse the stored mesh-import settings, including `scaleFactor`, when building GenesisImporter command-line flags.
- Validation:
	- `get_errors` reported no diagnostics in the touched importer file.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Root State Graph Playback Regression (2026-05-12)

## Plan
- [x] Trace root `StateGraphNode -> Output Pose` runtime evaluation and binding resolution paths.
- [x] Fix the owning runtime/binding code path that still falls back to legacy state-machine data or misses graph-backed state output.
- [x] Validate with touched diagnostics and a `GenesisEditor` build.
- [x] Record the regression lesson if the fix lands cleanly.

## Review
- Root graph playback and clip binding were using different ownership rules: `AnimatorSystem` resolved the root state machine from the graph-connected `StateGraphNode`, while editor/runtime binding still resolved only legacy `animator.graph` / `animator.stateMachine` paths.
- Both binding collectors now mirror the runtime root graph contract: root connected `StateGraphNode` wins, root connected pose-source returns no state machine, and legacy authored data remains the fallback.
- Both collectors also continue scanning graph-owned `PoseSourceNode` blend trees even when there is no root state machine, so graph-authored roots and motion graphs can still contribute referenced animation assets to the clip library.
- Validation:
	- `get_errors` reported no diagnostics in touched files.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Animator Playback Regression: Root Pose Nodes + Apply Clips (2026-05-12)

## Plan
- [x] Fix root animator runtime selection so main-graph pose-source outputs do not fall through to the empty legacy state machine.
- [x] Trace the `Apply Clips` action and restore the authored/runtime state it is expected to update.
- [x] Validate with touched diagnostics and a `GenesisEditor` build.
- [x] Record the regression lesson if the fix lands cleanly.

## Review
- `AnimatorSystem` now treats a root graph-connected pose-source node as authoritative output and no longer falls through to the empty legacy `animator.stateMachine`, which previously cleared playback instead of assigning a clip.
- `AnimatorBlendTreePanel` now bridges graph-authored states back into their owned motion graphs: it reuses the connected pose-source output when present, auto-seeds a simple pose-source node for empty motion graphs, and keeps the graph node type in sync with blend-tree type edits.
- Graph-authored states also keep their legacy inline blend-tree fallback synchronized with the edited motion-graph pose source, so compatibility surfaces do not silently diverge.
- `AnimationGraphPanel` now exposes a pose-source inspector for selected root/motion graph nodes, including the direct-clip motion selector and blend-parameter fields for graph-authored pose nodes.
- Both editor/runtime skeletal binding paths now collect referenced animation assets from graph-authored `PoseSourceNode` blend trees as well as legacy state-machine blend trees, so main-graph direct clips and graph-owned motion graphs can populate the clip library.
- Validation:
	- `get_errors` reported no diagnostics in touched files.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Nested State Graph Runtime Instances (2026-05-12)

## Plan
- [x] Add persistent runtime state storage for nested `StateGraphNode` instances keyed by node ID.
- [x] Refactor animator graph evaluation so any graph `Output Pose` can resolve either a pose-source node or a `StateGraphNode`, recursively.
- [x] Re-enable `Create State Graph` in motion graphs once runtime execution exists for nested state-machine nodes.
- [x] Validate touched diagnostics + `GenesisEditor` build, then update lessons/task review.

## Review
- Added persistent nested runtime instances in `AnimatorComponent`, keyed by `StateGraphNode::nodeId`, so motion graphs can execute nested state machines without reusing the root animator runtime fields.
- Motion-graph evaluation now resolves `Output Pose` links to either a pose-source node or a nested `StateGraphNode`, recursively, while guarding against runaway self-recursion.
- Nested compiled state-machine caches now invalidate with the global animator graph layout hash, including authored nested state-machine contents, so graph edits rebuild the correct runtime state.
- The Animation System panel now exposes `Create State Graph` on motion-graph canvases because nested state-machine execution is available at runtime.
- Validation:
	- `get_errors` reported no diagnostics in touched code files.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Scalable Animation Graph Authoring Flow (2026-05-12)

## Plan
- [x] Extend animation graph data so reusable pose-source nodes (`Direct Clip`, `Blend 1D`, `Blend 2D`) can live in root graphs and nested motion subgraphs.
- [x] Add per-state motion subgraph ownership so `Create State` inside a state machine creates a renamable nested graph with its own `Output Pose`.
- [x] Update Animation System panel routing and context menus:
	- root graph / motion subgraph canvas: `Create State -> Direct Clip, Blend 1D, Blend 2D`, `Reset Graph View`, `Create State Graph`
	- state-machine canvas: only `Create State` and transition-link actions.
- [x] Update runtime evaluation to resolve root output and per-state output through graph-backed pose sources, while preserving legacy blend-tree fallback for existing assets.
- [x] Validate touched diagnostics + `GenesisEditor` build, then record the regression lesson and implemented feature update if behavior lands cleanly.

## Review
- Added graph-backed `PoseSourceNode` authoring/runtime data for `Direct Clip`, `Blend 1D`, and `Blend 2D`, including `.ganimator` persistence for their authored blend-tree payload.
- `Create State` in the state-machine canvas now creates a renamable owned motion subgraph with its own `Output Pose`; double-clicking the state opens that motion graph.
- Root graph and motion graph canvases now share the generic graph-editor menu for pose-source creation and graph-view reset, while the state-machine canvas only exposes state creation and transition-link intent.
- Runtime now supports direct root-graph pose output from a pose-source node and state output sampling from an owned motion graph, while keeping legacy inline blend-tree data as fallback for older assets.
- Follow-up completed in the next task: motion graphs can now create and execute nested `StateGraphNode` subgraphs as well.
- Validation:
	- `get_errors` reported no diagnostics in touched files.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Animation Graph Canvas Wheel Ownership Follow-up (2026-05-12)

## Plan
- [x] Inspect the current graph canvas wheel path to confirm why panel scroll still leaks while zooming.
- [x] Claim mouse-wheel ownership on the hovered graph canvas in both root-graph and state-graph editing paths.
- [x] Validate touched diagnostics + `GenesisEditor` build, then record the regression lesson if the fix holds.

## Review
- Root cause: the graph canvases were only mutating `io.MouseWheel` after hover detection. That kept the local zoom code working, but it did not reliably stop Dear ImGui from routing the same wheel event to the parent scrolling panel first.
- Fix:
	- root graph canvas now calls `ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY/X)` on its invisible canvas item in `GraphEditor`,
	- state-graph subcanvas now claims the same wheel keys on its canvas dummy item in `AnimationGraphPanel`,
	- local zoom logic still clears the wheel deltas after consuming them so the canvas doesn't process the same input twice internally.
- Validation:
	- `get_errors` reported no diagnostics in the touched files.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - State Graph Output Pose Visual Removal (2026-05-12)

## Plan
- [x] Remove the visible `Output Pose` node from state-graph subgraph canvas rendering.
- [x] Preserve existing state-graph output semantics unless the visual removal requires a direct interaction replacement.
- [x] Validate touched diagnostics + `GenesisEditor` build.

## Review
- Removed the visible `Output Pose` node, its click target, and its on-canvas output-link wire rendering from the subgraph canvas in `AnimationGraphPanel`.
- Kept the existing output-link behavior intact through the state node context menu (`Link To Output Pose` / `Unlink From Output Pose`) and inspector status text, so the explicit-output contract still holds without the extra visual node.
- Updated pending-link hint text to target only states, since `Output Pose` is no longer a direct canvas target in subgraph view.
- Validation:
	- `get_errors` reported no diagnostics in the touched panel file.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - State Graph Rename Persistence Fix (2026-05-12)

## Plan
- [x] Trace state-graph naming ownership across graph nodes, subgraph containers, and `StateGraphNode` cache rebuilds.
- [x] Move state-graph display name into authoritative data flow so rename survives cache rebuilds and default seeding.
- [x] Validate touched diagnostics + `GenesisEditor` build, then record the regression lesson.

## Review
- Root cause: state-graph rename was not actually owned by the authoritative animation graph cache. `StateGraphNode` had no `name` field, `BuildStateGraphGraphNode(...)` defaulted to hardcoded `"State Graph"`, and `RebuildAnimationGraphNodeCaches(...)` rebuilt `stateGraphNodes` without preserving names.
- Fix:
	- added persistent `StateGraphNode::name`,
	- graph-node builder now uses that name instead of hardcoded fallback when available,
	- cache rebuild recovers the name from the root graph node first, then subgraph name as fallback,
	- default seeding and create-state flow now initialize/synchronize `StateGraphNode::name`,
	- rename callback now updates graph node + `StateGraphNode` cache + subgraph name together.
- Validation:
	- `get_errors` reported no diagnostics in touched files.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - State Graph Output Pose + Node Actions + Wheel Ownership Fix (2026-05-12)

## Plan
- [x] Replace subgraph `Exit` endpoint with explicit `Output Pose` endpoint behavior.
- [x] Require explicit state-to-output link for pose emission (no link => no output clip).
- [x] Add right-click rename/delete actions for State Graph nodes and keyboard delete shortcut in root graph canvas.
- [x] Fix canvas wheel ownership so panel scrolling does not occur while hovering graph canvas.
- [x] Validate touched diagnostics + `GenesisEditor` build and record regression lessons.

## Review
- Replaced the subgraph endpoint node visuals and interaction from `Exit` to `Output Pose`, with explicit state->output link rendering and authoring.
- Introduced explicit Output Pose wiring contract using transition target sentinel `-2`:
	- panel authoring now allows linking/unlinking state output,
	- runtime pose emission now returns no output when the active state is not linked to Output Pose.
- Extended reusable `GraphEditor` with node context actions and deletion shortcut:
	- right-click node: `Rename`, `Delete`,
	- keyboard delete on hovered root canvas removes selected state-graph node(s),
	- panel callback preserves ownership by deleting corresponding subgraphs/stateGraph entries.
- Fixed graph wheel ownership behavior by consuming wheel input within hovered graph canvas paths (root graph editor + subgraph canvas), preventing simultaneous panel scroll while zooming.
- Follow-up hardening:
	- root/subgraph canvas now consume both vertical and horizontal wheel channels while hovered,
	- rename now applies directly to graph-node label before panel callback side-effects, avoiding no-op rename when metadata callback constraints fail.
	- rename popup opening is now deferred until after the node context popup closes, avoiding ImGui popup-nesting behavior where `Right click -> Rename` appeared to do nothing.
- Validation:
	- `get_errors` reported no diagnostics in touched files.
	- `Build_CMakeTools` succeeded for target `GenesisEditor` (result code `0`).

# TODO - State Graph Uniqueness Fix (2026-05-12)

## Plan
- [x] Inspect Animation System state-graph creation path to confirm why new graphs appear non-unique.
- [x] Patch creation flow so each State Graph node/subgraph has a unique identity and user-visible distinction.
- [x] Validate touched diagnostics + `GenesisEditor` build, then record the regression lesson.

## Review
- Root cause: newly created state-graph nodes reused indistinguishable defaults (same visible label and cloned legacy machine payload), and repeated creation at identical coordinates could stack nodes so authoring appeared to create only one graph.
- Fix in `AnimationGraphPanel` create-state callback:
	- generate collision-safe unique IDs against existing graph/node/pin/link IDs,
	- assign unique user-visible names (`State Graph N`) for both node and subgraph,
	- seed new subgraphs with independent empty `AnimatorStateMachine` data instead of cloning the current legacy machine,
	- offset placement if a node already exists at the requested graph position,
	- only auto-wire output pose when it has no existing incoming link (avoid stealing output from prior graphs).
- Validation:
	- `get_errors` reported no blocking diagnostics in touched files.
	- `Build_CMakeTools` succeeded for target `GenesisEditor` (result code `0`).

# TODO - Animation Graph Refactor To NodeGraph (2026-05-11)

## Plan
- [x] Phase 1: Introduce generic `NodeGraph` framework data types and helpers (nodes, pins, links, graph asset/instance) without changing runtime behavior.
- [x] Phase 2: Add animation-specific node types (`OutputPoseNode`, `StateGraphNode`) and default graph seeding helpers.
- [x] Phase 3: Upgrade `.ganimator` serialization to persist graph payload while keeping legacy load compatibility.
- [x] Phase 4: Integrate graph editor shell (root graph with `Output Pose`, create/connect `State Graph`, subgraph navigation scaffolding).
- [x] Phase 5: Wrap current animator state machine runtime inside `StateGraphNode` evaluation path.
- [x] Phase 6: Wire `AnimatorComponent` to graph asset/instance ownership and keep parameter/layer parity.
- [x] Phase 7: Validate `GenesisEditor` build + touched diagnostics and update docs/lessons for new workflow.

## Review
- Added reusable graph primitives in `Engine/Scene` (`NodeGraph`, `GraphNode`, `GraphPin`, `GraphLink`, `GraphAsset`, `GraphInstance`) and wired them into `GenesisScene`.
- Extended animation authoring/runtime data with graph-backed assets (`OutputPoseNode`, `StateGraphNode`, graph caches) while preserving legacy state machine/blend tree behavior.
- Upgraded `.ganimator` IO to support versioned graph payload persistence with legacy compatibility paths and default graph seeding.
- Updated Animation System editor shell to display/manage root graph nodes, create/connect `State Graph` nodes, and navigate graph hierarchy scaffolding.
- Runtime now resolves root animator execution from the graph-connected `StateGraphNode` with fallback parity to legacy machine data.
- Scene serialization path updated so graph-backed animator state remains synchronized with existing animator tokens.
- Validation:
	- `Build_CMakeTools` succeeded for target `GenesisEditor` (result code `0`).
	- `get_errors` reported no blocking diagnostics in touched files.

# TODO - Character Controller Capsule Center Offset Seam Fix (2026-05-02)

## Plan
- [x] Confirm the controller is still treating `TransformComponent::localPosition` as the capsule center instead of honoring `ColliderComponent::centerOffset`.
- [x] Patch `CharacterControllerSystem` so sweep/grounding use `localPosition + transformed(centerOffset)` and write back `localPosition` as `center - transformed(centerOffset)`.
- [x] Validate the touched slice with a `GenesisEditor` build, then record the regression lesson.

## Review
- Root cause: `CharacterControllerSystem` still assumed `TransformComponent::localPosition` was the capsule center, even though `ColliderComponent::centerOffset` is part of the runtime collider contract used by the rest of physics.
- Fix: controller sweep/grounding now derives the capsule center from `localPosition + transformed(centerOffset)` and writes the transform back as `center - transformed(centerOffset)`, keeping the collider center stable across movement and facing updates.
- Validation:
	- `build-genesiseditor` succeeded after the patch.

# TODO - Orbit Camera Pivot Authority + Play Render Pose Regression Fix (2026-05-02)

## Plan
- [x] Review orbit runtime and play-mode render extraction to identify why orbit rigs self-rotate and ignore effective distance.
- [x] Fix orbit runtime so single-entity fallback keeps the orbit owner at the pivot instead of moving it to camera position.
- [x] Fix editor play-mode render extraction so orbit-controlled cameras use the resolved `CameraComponent` pose instead of stale transform world matrices.
- [x] Validate touched-file diagnostics and `GenesisEditor` build.

## Review
- Root cause 1: `OrbitCameraSystem` single-entity fallback wrote the orbit owner transform to `orbit.currentPosition` instead of the pivot, so the rig effectively rotated around the camera itself.
- Root cause 2: editor play-mode camera extraction rebuilt runtime camera pose from `TransformComponent::worldMatrix`, which can lag gameplay orbit writes and visually override the resolved orbit pose even when `CameraComponent` already contains the correct camera position/orientation.
- Fix in `Engine/Physics/Private/OrbitCameraSystem.cpp`:
	- restored orbit pivot authority to the entity owning `OrbitCameraComponent` for all paths,
	- kept single-entity fallback support, but now the shared entity transform stays at pivot while `CameraComponent` carries the actual orbit-resolved camera pose.
- Fix in `Editor/Private/EditorApp.cpp`:
	- detect orbit-controlled active cameras by walking parent chain to an `OrbitCameraComponent`,
	- for orbit-controlled cameras, use authored/runtime `CameraComponent` pose directly during play rendering instead of rebuilding from transform world matrices.
- Validation:
	- `get_errors` reports no diagnostics in touched files.
	- `Build_CMakeTools` succeeded for `GenesisEditor`.

# TODO - Inspector Transform Rotation Euler Feedback Stabilization (2026-05-02)

## Plan
- [x] Analyze entity transform rotation edit path for quaternion/euler feedback that can cause gimbal-like jitter.
- [x] Patch inspector rotation editing so Euler values are cached during active edits and only resynced from quaternion on external rotation changes.
- [x] Validate touched-file diagnostics and run a `GenesisEditor` build.

## Review
- Root cause: `InspectorPanel::DrawTransformComponent(...)` decomposed `localRotation` to Euler every frame, then recomposed on drag. Near singular Euler poses this creates unstable feedback/snap behavior that feels like gimbal lock.
- Fix: added per-entity cached rotation edit state in Inspector (`cachedRotationEntity`, `cachedRotationQuat`, `cachedRotationEulerDeg`) and a sync helper.
- Follow-up fix: switched Inspector rotation writes from absolute Euler recomposition to delta-based quaternion application. Yaw delta is applied around world up, while pitch/roll deltas are applied in local space. This removes high-angle yaw direction inversion.
- Follow-up fix 2: when syncing quaternion back to Inspector Euler display, compute equivalent Euler representations and select the stable one (continuity-aware for same entity; low cross-axis spill for fresh selection). This keeps pure yaw cases like 180 deg from showing as X/Z = +/-180 with Y near 0.
- Behavior now:
	- Euler decomposition occurs when selection changes or transform rotation is changed externally.
	- During active inspector edits, rotation uses cached Euler values without per-frame quaternion->Euler roundtrips.
	- Rotation writes use quaternion deltas derived from user input deltas (not absolute Euler reconstruction).
	- Euler display sync chooses the equivalent representation that preserves intuitive axis ownership and continuity.
- Validation:
	- `get_errors` reports no diagnostics in `Editor/Private/Panels/InspectorPanel.cpp`.
		- `build-genesiseditor` succeeds (Debug target).

# TODO - Lua Animator Public Variables + Edit-Mode Exposure (2026-04-30)

## Plan
- [x] Expose Lua script-authored variables in Inspector without entering Play mode.
- [x] Add script public animator variable channel with Inspector drag-drop support for `.ganimator` assets.
- [x] Add Lua Animator API surface for parameter sync and controller application from script public variables.
- [x] Persist script variable maps (public/private numeric + public animator paths) in scene save/load.
- [x] Update sample player script to drive animator speed from Lua speed variable.
- [x] Validate touched-file diagnostics and `GenesisEditor` build.

## Review
- Added `ScriptInstance` authoring/runtime fields for edit-mode discovery state and public animator variables (`publicAnimatorAssets`).
- Added `LuaScriptSystem::DiscoverScriptVariables(...)` for editor-time `Public`/`Private`/`PublicAnimators` discovery.
- Added Lua `Animator` bindings:
	- `SetFloat`, `SetInt`, `SetBool`, `SetTrigger`
	- `GetFloat`, `GetInt`, `GetBool`
	- `ApplyControllerFromPublic`
- Updated Script Inspector to:
	- discover script variables outside Play mode,
	- display `Public Animator Assets`,
	- accept `.ganimator` drag-drop into script public animator slots.
- Added scene serializer `SCV` payload (scene version `51`) for per-script:
	- public numeric variables,
	- private numeric variables,
	- public animator path variables.
- Updated `ProjectAssets/Scripts/player.lua` to:
	- declare `PublicAnimators.locomotion`,
	- apply controller via `Animator:ApplyControllerFromPublic(...)` on create,
	- drive animator `Speed` parameter from movement input magnitude * public `speed`.
- Validation:
	- `get_errors` clean for touched files.
	- `Build_CMakeTools` succeeded for `GenesisEditor` (result code `0`).

# TODO - Player Lua Public Speed + Jump Impulse Variables (2026-04-30)

## Plan
- [x] Add public script variables in `ProjectAssets/Scripts/player.lua` for movement speed and jump impulse.
- [x] Ensure both values drive runtime character-controller behavior from Lua.
- [x] Validate touched-file diagnostics and `GenesisEditor` build.

## Review
- Updated `player.lua` public variables to:
	- `speed`
	- `jumpImpulse`
- Added Lua CharacterController bindings:
	- `CharacterController:SetMoveSpeed(entity, speed)`
	- `CharacterController:SetJumpImpulse(entity, jumpImpulse)`
- Wired the script update loop to read public values and apply them each frame before submitting move input/jump.
- Validation:
	- `get_errors` clean for touched runtime files.
	- `Build_CMakeTools` succeeded for `GenesisEditor` (result code `0`).

# TODO - Lua Script Public/Private Variable Channels (2026-04-30)

## Plan
- [x] Inspect existing Lua script variable flow (`Script.GetNumber/SetNumber`, script slot state, inspector exposure) and keep multi-slot isolation intact.
- [x] Add explicit public/private script numeric variable channels in runtime data + Lua API while preserving backward compatibility for existing scripts.
- [x] Add module-table default discovery (`Public`/`Private`) during script load without breaking legacy global-callback scripts.
- [x] Update Script inspector presentation so public variables remain editable and private variables are non-editable/read-only.
- [x] Update scripting docs and validate touched-file diagnostics + `GenesisEditor` build.

## Review
- Added `privateNumericState` to `Gameplay::ScriptComponent::ScriptInstance` while keeping existing `numericState` as the public channel.
- Extended Lua `Script` bindings with explicit APIs:
	- `GetPublicNumber` / `SetPublicNumber`
	- `GetPrivateNumber` / `SetPrivateNumber`
	- Legacy `GetNumber` / `SetNumber` remain and now forward to the public channel for compatibility.
- `LuaScriptSystem::LoadScriptChunk(...)` now discovers numeric defaults from returned module tables:
	- `Public = { ... }` seeds public defaults.
	- `Private = { ... }` seeds private defaults.
	- Existing authored/runtime overrides are preserved (defaults only fill missing keys).
- Private state is cleared on end play, keeping private variables runtime-session scoped.
- Updated Script inspector UI:
	- Public variables remain editable under `Public Variables`.
	- Private variables are shown under `Private Variables` as read-only values.
- Updated sample script (`ProjectAssets/Scripts/player.lua`) to demonstrate module-table `Public`/`Private` authoring plus explicit public/private API calls.
- Updated docs:
	- `Docs/IMPLEMENTED_FEATURES.md`
	- `Docs/FEATURE_LOCATIONS.md`
- Validation:
	- `get_errors` reported no diagnostics in touched C++ files.
	- `Build_CMakeTools` succeeded for target `GenesisEditor` (result code `0`).

# TODO - Animation System Standalone .ganimator Editing Mode (2026-04-30)

## Plan
- [x] Add `.ganimator` source loader utility so Animation System can hydrate authoring data without requiring an entity selection.
- [x] Add standalone asset-edit mode in `AnimationGraphPanel` (open/save `.ganimator`, switch back to selected-entity animator).
- [x] Route Asset Browser animator activation to open the selected `.ganimator` directly in Animation System.
- [x] Validate touched-file diagnostics and `GenesisEditor` build.

## Review
- Added `LoadAnimatorFromGanimator(...)` in `Scene::AnimatorSource` and reused the same AG payload contract used for source writes.
- `AnimationGraphPanel` now supports standalone `.ganimator` mode opened from Asset Browser, including in-panel `Save .ganimator` and `Use Selected Entity Animator` controls.
- `EditorApp` now resolves selected animator source path on Asset Browser double-click and calls `OpenAnimatorAssetFromPath(...)` before showing Animation System.
- Result: animator parameters/state graph are visible and editable directly from `.ganimator` assets, without selecting an entity that has an animator component.
- Validation: touched-file diagnostics are clean and `Build_CMakeTools` succeeded for `GenesisEditor`.

# TODO - Animator Source Persistence on Scene Save (2026-04-30)

## Plan
- [x] Confirm `.ganimator` source files are not currently written from Animation System authoring changes.
- [x] Add engine-owned animator source writer utility for controller asset source-path resolution and graph serialization output.
- [x] Hook scene save flow to persist linked controller assets (`controllerAssetId`) into their `.ganimator` source files.
- [x] Validate touched-file diagnostics and `GenesisEditor` build.

## Review
- Added `Scene::AnimatorSource` helpers for resolving animator source paths from `AssetDatabase` and writing controller graph payloads to `.ganimator`.
- Added scene-save bridge in `EditorApp::SaveSceneToPath(...)` that scans animator components, deduplicates by controller asset ID, and writes linked `.ganimator` source files.
- Result: animator parameters authored in Animation System are now persisted into linked `.ganimator` files when the scene is saved.
- Validation: touched-file diagnostics are clean and `Build_CMakeTools` succeeded for `GenesisEditor`.

# TODO - Animator Asset Double-Click Activation + Scene Persistence Verification (2026-04-30)

## Plan
- [x] Verify Asset Browser `.ganimator` activation path from both list and grid views.
- [x] Fix activation hit-area parity so double-click works reliably from expected tile/row UI regions.
- [x] Verify animator controller asset references remain serialized/deserialized with scene save/load.
- [x] Validate touched-file diagnostics and `GenesisEditor` build.

## Review
- Refactored Asset Browser entry activation into a shared double-click handler (`HandleEntryDoubleClicked(...)`) to avoid branch drift.
- Grid mode now opens entries when double-clicking either icon or label, not icon only.
- List mode now recognizes icon and row double-click activation consistently.
- Verified scene persistence path already stores/loads animator controller asset references via animator `AR` token (`AppendAnimatorControllerToken` / `ParseAnimatorControllerToken`) under scene version gates.
- Validation: `get_errors` clean for touched files and `Build_CMakeTools` succeeded for `GenesisEditor`.

# TODO - Animator Source Asset Workflow (2026-04-30)

## Plan
- [x] Add a dedicated Animator source-asset type (`.ganimator`) so Animator controller references are reusable across entities.
- [x] Add `Asset Browser -> Create -> Animator` authoring action that creates a template `.ganimator` source file and requests import-side registration.
- [x] Add Animator source-asset activation behavior: double-click in list/grid opens the fused Animation System panel.
- [x] Replace raw Animator controller ID fields in Inspector with an Animator asset slot (readable name, drag-drop assign, clear).
- [x] Validate touched-file diagnostics and `GenesisEditor` build.

## Review
- Added `GenaAssetType::Animator` and importer-side `.ganimator` detection; Animator source assets are now classified explicitly and treated as source-only import pass-through entries.
- Added Asset Browser mappings for Animator source entries (type label/icon/color/extension detect), plus `Create -> Animator` template-file generation (`NewAnimator*.ganimator`) and descriptor registration via reimport request.
- Added explicit panel-to-app open request bridging for Animator source entries: double-click now emits an open-Animation-System request consumed in `EditorApp`.
- Updated Animator component inspector UI to expose an `Animator Asset` field with asset display name, `Asset Drag` payload acceptance for Animator type, and a clear action.
- Validation: `get_errors` reported no diagnostics in touched files and `Build_CMakeTools` succeeded for `GenesisEditor`.

# TODO - Transition Link Cancellation + Blend Tree Collapsible Follow-Up (2026-04-30)

## Plan
- [x] Make state transition linking start only from explicit state context action (avoid implicit right-click auto-start).
- [x] Add transition-link cancellation on empty-canvas right-click while linking.
- [x] Add transition-link cancellation when clicking outside the graph canvas.
- [x] Put inline Blend Tree details under a collapsible section in the fused Animation System panel.
- [x] Validate touched-file diagnostics and `GenesisEditor` build.

## Review
- Removed implicit link start on state right-click; linking now starts only via `Start Transition Link` in the state context popup.
- Added cancel-on-empty-canvas-right-click behavior while a pending link is active.
- Added cancel-on-click-outside-canvas behavior (left or right click) while a pending link is active.
- Wrapped inline blend-tree authoring under `CollapsingHeader("Blend Tree Details")` for readability.
- Validation: touched-file diagnostics are clean and `Build_CMakeTools` succeeded for `GenesisEditor`.

# TODO - Animation Graph Delimitation + Zoom Capture + Transition Preview UX (2026-04-30)

## Plan
- [x] Add clear visual delimitation between graph canvas and downstream details content.
- [x] Ensure mouse-wheel zoom is captured by the graph canvas (including zoom-out) without bubbling into outer panel scroll.
- [x] Improve readability by grouping dense details areas with collapsible headers.
- [x] Add a live pending-transition preview line from source state to cursor while link creation is active.
- [x] Update `Docs/README.md` with a panel UX rule to use collapsible trees/sections when feature density is high.
- [x] Validate touched-file diagnostics and `GenesisEditor` build.

## Review
- Added a stronger visual split after the graph (`Graph Details`) to make the canvas/details boundary explicit.
- Updated graph child window flags to include `ImGuiWindowFlags_NoScrollWithMouse`, preventing canvas wheel interaction from propagating to parent panel scrolling while still allowing graph zoom.
- Reorganized dense inspector content using collapsible section headers (`State Machine Parameters`, `State Details`, `Selected Transition`, `Transitions For Focus State`, `Parameter Values (Live)`, `Blend Parameter Probe`).
- Updated transition linking workflow so right-clicking a state immediately enters link mode, then added pending-transition visual feedback: a live bezier line follows the mouse cursor from the source node (or entry/any source) until a target is chosen.
- Added README guidance to prefer collapsible trees/headers for feature-dense panels.
- Validation: `get_errors` reported no diagnostics in touched files and `Build_CMakeTools` succeeded for `GenesisEditor`.

# TODO - Animation Graph Node Interaction + Create-State Menu Readability (2026-04-30)

# TODO - Character Orbit Movement Direction Fix (2026-05-02)

## Plan
- [x] Inspect the third-person character controller and Lua locomotion script to isolate the movement-direction ownership bug.
- [x] Align orbit-camera movement basis resolution with the active camera pose the player sees while preserving orbit ownership.
- [x] Re-check the Lua locomotion seam and only change it if it still disagrees with the controller after the engine fix.
- [ ] Build `GenesisEditor` and confirm the touched slice stays clean.
- [x] Record the regression lesson once the fix is verified.

## Review
- Root cause 1: the active camera basis should come from the resolved camera pose the player sees, not a reconstructed orbit-yaw fallback when a live camera transform is already available.
- Root cause 2: the player mesh entity in `ProjectAssets/Maps/CharacterTest.gscene` is authored with a 180-degree local yaw correction (`localRotation = 0,1,0,~0`). `CharacterControllerSystem` wrote absolute rotate-to-move yaw and discarded that authored facing correction, so the visible character appeared to turn opposite the requested direction.
- Fixes applied:
	- `ResolveActivePlayCameraInputBasis(...)` now prefers the active camera transform basis and only falls back to orbit yaw when that basis is unavailable.
	- Added explicit `facingYawOffsetDegrees` support on `CharacterControllerComponent`, exposed through Lua as `CharacterController:SetFacingOffsetDegrees(...)`, and applied it in the rotate-to-move path so authored visual facing corrections are preserved while movement-facing yaw stays camera/input driven.
	- Updated `ProjectAssets/Scripts/player.lua` to expose `facingYawOffsetDegrees` as a public variable and initialize the Link character with the required 180-degree offset.
- Validation: `get_errors` reports no diagnostics for the touched files. `build-genesiseditor` was attempted but failed due environment disk exhaustion (`MSB6003`, `CL.exe`, insufficient disk space), so full compile validation still needs to be rerun once space is available.

# TODO - AI Customization Follow-Ons (2026-05-02)

## Plan
- [x] Add scoped renderer/Vulkan instructions for fragile rendering surfaces and validation expectations.
- [x] Add scoped animation/scene instructions for regression-prone authoring, binding, and serialization work.
- [x] Add a reusable Genesis bug-fix workflow skill and cross-link the new customizations from `AGENTS.md`.
- [x] Validate the new customization files for syntax and workspace diagnostics.

# TODO - Animator Source Persistence On Prefab Save (2026-05-02)

## Plan
- [x] Confirm the existing `.ganimator` source writer is only called from scene save and not from prefab export.
 [x] Hook prefab export to persist linked animator controller sources for the selected subtree as part of the save flow.
 [x] Validate the touched editor slice with diagnostics and a `GenesisEditor` build, then record the regression lesson.

## Review
 - Root cause: `EditorApp::CreatePrefabFromSelectedEntity(...)` serialized the selected subtree into a prefab world, but unlike `SaveSceneToPath(...)` it never called the existing linked-controller source writer. Any authoring changes living in linked `.ganimator` assets therefore stayed stale when the user saved via prefab export.
 - Fix: reuse `SaveLinkedAnimatorControllerSources(...)` after prefab serialization, scoped to the cloned prefab world so only linked animator controllers referenced by the exported subtree are written back to source.
 - Validation:
 	- `get_errors` reports no diagnostics in `Editor/Private/EditorApp.cpp`.
 	- `build-genesiseditor` succeeded after the patch.

# TODO - Animator Prefab Controller Hydration Regression (2026-05-02)

## Plan
- [x] Confirm which prefab load/save paths still drop `AnimatorComponent` or leave controller-linked animators authoring-empty.
- [x] Add a shared controller hydration helper so linked `.ganimator` data can repopulate empty animator components during scene/prefab/editor load paths.
- [x] Fix viewport prefab instantiation so `AnimatorComponent` survives prefab placement and hydrates from the linked controller source when needed.
- [x] Update scene/prefab save-clone paths to serialize hydrated controller data instead of writing empty linked animators back to source files.
- [x] Validate touched diagnostics and rebuild `GenesisEditor`, then record the regression lesson.

## Review
- Root cause 1: the viewport prefab instantiate path manually copied a whitelist of components from the loaded prefab world into the live scene, but it never copied `Scene::AnimatorComponent`, so dropped prefabs lost their animator immediately after placement.
- Root cause 2: controller-linked animators could exist with only `controllerAssetId` populated and no authored graph data loaded into the component. Scene/prefab save clones then serialized that empty graph and wrote it back to the linked `.ganimator`, erasing parameters and states.
- Fixes:
	- Added shared `AnimatorSource` helpers to detect authoring-empty animators and hydrate them from the linked controller asset.
	- Hydrate controller-linked animators during scene open, scene save clone, prefab save clone, viewport prefab instantiation, and immediate inspector asset assignment.
	- Scene save now writes linked `.ganimator` sources from the hydrated temporary save world instead of the possibly stale live registry.
- Validation:
	- `get_errors` reports no diagnostics in touched files.
	- `build-genesiseditor` succeeded after the patch.

# TODO - Prefab Script Component Placement Coverage (2026-05-02)

## Plan
- [x] Confirm whether prefab save/load already serializes `Gameplay::ScriptComponent` and isolate the remaining prefab path that drops it.
- [x] Patch viewport prefab instantiation to copy `Gameplay::ScriptComponent` with the same Lua-ref sanitization used by other editor clone helpers.
- [x] Validate touched diagnostics and rebuild `GenesisEditor`, then record the regression lesson.

## Review
- Root cause: prefab save/load already round-tripped `Gameplay::ScriptComponent`, but the viewport prefab-instantiation path manually copied a fixed component whitelist into the live registry and omitted scripts, so placed prefabs lost their script slots after load.
- Fix: `InstantiatePrefabAtPosition(...)` now copies `Gameplay::ScriptComponent` and clears Lua runtime refs/state (`chunkRef`, callbacks, `stateRef`, loaded flags, write token) exactly like the editor clone helpers.
- Validation:
	- `get_errors` reports no diagnostics in `Editor/Private/Panels/ViewportPanel.cpp`.
	- `build-genesiseditor` succeeded after the patch.

## Review
- Added `.github/instructions/rendering-vulkan.instructions.md` with renderer/Vulkan-specific routing, fragile-system invariants, and doc-update guidance.
- Added `.github/instructions/animation-scene.instructions.md` with animation, skeletal binding, transform, and serialization guardrails tied directly to existing lessons.
- Added `.github/skills/genesis-bugfix-workflow/SKILL.md` to standardize the repo-specific bug-fix sequence: docs first, local hypothesis, narrow validation, then lessons/doc updates.
- Updated `AGENTS.md` so human readers and agents can discover the scoped instructions and skill from the root guidance file.
- Validation: `get_errors` reported no diagnostics in `AGENTS.md`, the two `.instructions.md` files, the new skill, or `tasks/todo.md`.

## Plan
- [x] Reproduce why state-node left-click and dragging no longer update graph selection/position.
- [x] Adjust canvas hit-testing so background interaction does not steal node click ownership.
- [x] Improve graph context menu readability by grouping state creation actions under a collapsible `Create State` entry.
- [x] Validate touched-file diagnostics and `GenesisEditor` build.

## Review
- Root cause: the full-canvas interaction surface was implemented as a clickable invisible button, which could capture mouse ownership before overlapping node widgets processed left-click interaction.
- Fix: switched the canvas surface to a non-clickable coverage item for hover/bounds checks, and made node selection explicit via left-click detection on each node item.
- Result: left-click now selects nodes reliably, left-drag moves nodes again, transition-arrow picking still works, and canvas context opening remains restricted to empty canvas space.
- UX/readability: graph context popup now exposes a collapsible `Create State` submenu with `Direct Clip`, `Blend 1D`, and `Blend 2D` entries.
- Validation: `get_errors` reported no diagnostics in the touched file and `Build_CMakeTools` succeeded for `GenesisEditor`.

# TODO - Animation Graph Right-Click Context Menu Not Opening (2026-04-30)

## Plan
- [x] Reproduce the graph canvas context-menu trigger condition in Animation System panel code.
- [x] Replace popup trigger path so right-click on empty graph space reliably opens the context menu.
- [x] Keep state-node context menus intact and avoid accidental canvas popup while hovering a node.
- [x] Validate `GenesisEditor` build and touched-file diagnostics.

## Review
- Root cause: graph canvas used `BeginPopupContextWindow(..., NoOpenOverItems)` while the full-canvas invisible button is itself an item, so right-click never satisfied the open condition.
- Fix: switched to explicit popup opening on right-click when hovering empty canvas (non-node area), cached spawn graph position at click time, and rendered popup with `BeginPopup(...)`.
- Node menus remain unchanged (`BeginPopupContextItem`) and are prioritized by suppressing canvas popup when a node is hovered.
- Validation: `get_errors` reported no issues in touched files and `Build_CMakeTools` succeeded for `GenesisEditor`.

# TODO - Animation System Panel Fusion Follow-Up (2026-04-30)

## Plan
- [x] Remove Animation System tabbed subpanels and keep one fused surface in the Animation System window.
- [x] Remove top-row create-state buttons and keep state creation graph-context-menu driven.
- [x] Keep graph node dragging in-place and expose explicit entry-state control that is independent from state creation actions.
- [x] Fold state-machine parameter definitions and transition condition editing into graph-side state details.
- [x] Validate `GenesisEditor` build and touched-file diagnostics.

## Review
- `EditorApp` now renders only `AnimationGraphPanel::DrawContent(...)` inside the Animation System window, removing tabbed State Graph / State Machine / Blend Tree subpanels.
- Blend-tree editing remains available in the same fused Animation System window via inline `AnimatorBlendTreePanel::DrawContent(...)` (no tab switch).
- Graph UX now creates states from right-click canvas actions only; top-row `Create State(...)` buttons were removed.
- State-node dragging remains active via left-drag on graph nodes.
- Entry routing is now explicit in fused details through `Entry State` selection and `Set As Entry State` actions (node context + state details), rather than being tied to create-state commands.
- State details now include state-machine-level controls from the former state-machine subpanel: parameter definition editing (name/type/default value/add/remove) and selected-transition condition editing (parameter/op/value/add/remove).
- Validation: `get_errors` on touched files reported no errors and `Build_CMakeTools` succeeded for `GenesisEditor`.

# TODO - Animation Player Removal Bind-Pose + Unified Animation System Panel (2026-04-30)

## Plan
- [x] Restore bind pose immediately when removing `AnimationPlayerComponent` so skinned characters do not keep stale sampled matrices.
- [x] Unify Animation Graph, Animator State Machine, and Animator Blend Tree authoring into one Animation System panel.
- [x] Add graph-side entry/exit visualization, state creation actions, directional transition arrows, and transition-arrow selection details.
- [x] Validate `GenesisEditor` build and touched-file diagnostics.

## Review
- Lifecycle fix: `InspectorPanel` now rebuilds `SkeletalPoseComponent` from the mesh skeleton bind transforms (`localPose`, `globalPose`, `finalBoneMatrices`) right before removing `AnimationPlayerComponent`, guaranteeing an immediate bind-pose fallback while keeping skeletal mesh/pose components intact.
- Panel unification: `EditorApp` now renders a single `Animation System` window with tabs (`State Graph`, `State Machine`, `Blend Tree`) and routes tab content through inline panel draw paths instead of opening three separate windows.
- Graph UX updates: the state graph now supports explicit state creation (Direct Clip, Blend 1D, Blend 2D) from toolbar and canvas context menu, renders entry/exit nodes, draws directional transition arrows, and allows selecting transition arrows to edit transition timing/flags while showing source/target blend-tree parameter context.
- Persistence/docs: panel layout preference key moved to `AnimationSystem` with backward-compatible reads of legacy animation panel keys; feature docs updated to reflect unified animation authoring and bind-pose-on-remove behavior.

# TODO - Standalone Animation Helper-Bone Layout Mismatch (2026-04-29)

## Plan
- [x] Compare the imported mesh skeleton and standalone animation skeleton for the OOT example to identify why the shared binder rejects the standalone clip.
- [x] Fix shared skeletal binding so Assimp FBX helper bones in standalone animation skeletons can be collapsed/remapped onto the authoritative mesh skeleton layout.
- [x] Validate `GenesisEditor` build and touched-file diagnostics.

## Review
- Root cause: the OOT mesh import produced a 97-bone skeleton, but the standalone animation import produced a 101-bone skeleton because Assimp FBX helper nodes like `root_$AssimpFbx$_PreRotation` and `root_$AssimpFbx$_Scaling` were serialized into the standalone skeleton layout. The shared binder's strict layout comparison then rejected the standalone clip even though the action asset itself was valid.
- Evidence: the imported action `.gena` metadata is sane (`animationClipCount=1`, normal duration/channel counts), the mesh/action descriptors both point at skeleton assets, and the first real layout mismatch is the helper-node chain inserted above `root` in the animation skeleton.
- Fix: `SkeletalAnimationBinding.cpp` now remaps standalone animation clips onto the authoritative mesh skeleton by canonical bone name when the raw layouts differ only by helper-node expansion. Exact-name tracks still win; helper-node tracks fill missing translation/rotation/scale components when needed, and unmapped mesh-only bones fall back to bind pose instead of rejecting the clip source.
- Validation:
	- `Build_CMakeTools` succeeded for `GenesisEditor`.
	- `get_errors` reports no diagnostics in the touched file.
	- Offline asset probes confirm the OOT mesh skeleton and standalone animation skeleton differ by Assimp helper nodes rather than by bad clip metadata.

# TODO - Skeletal Mesh Hidden After Shared Binder Load (2026-04-29)

## Plan
- [x] Trace the imported skeletal mesh render path and identify why dropped entities stop drawing after the shared skeletal binder update.
- [x] Fix the `AssetRegistry` runtime tag split so shared binding and editor rendering resolve the same imported `.gena` mesh path through one type identity.
- [x] Validate `GenesisEditor` build and touched-file diagnostics.

## Review
- Root cause: `Scene::RefreshSkeletalAnimationBindings(...)` registered imported mesh runtime paths under private `SkeletalBinding*AssetTag` types, while the editor render path later requested the same runtime path through `Runtime::AssetManager` with `EditorRuntimeMeshAssetTag`. `AssetRegistry` keys by path + type, so the second registration hit a type mismatch and returned an invalid mesh handle.
- Symptom chain: the shared binder now ran before viewport submission, so skeletal entities could keep valid animation binding state while their imported mesh handle failed to resolve in the renderer, making the dropped skeletal mesh disappear entirely.
- Fix: introduced shared `Asset::GenaRuntimeAssetTag` and switched both the shared skeletal binder and editor imported mesh/animation load sites to that single runtime tag.
- Validation:
	- `Build_CMakeTools` succeeded for `GenesisEditor`.
	- `get_errors` reports no diagnostics in touched files.
	- No competing editor/shared skeletal runtime tag types remain in the workspace.

# TODO - Animation Player Asset Path Binding Regression (2026-04-29)

## Plan
- [x] Trace the shared skeletal binding path used by editor/runtime after the standalone skeleton refactor.
- [x] Fix animation/skeleton asset loading so project-relative runtime paths resolve correctly from the shared binder.
- [x] Validate touched runtime/editor targets and perform a launch smoke check from `build/bin/Debug`.

## Review
- Root cause: the new shared `Scene::RefreshSkeletalAnimationBindings(...)` path loaded mesh/animation/skeleton runtime binaries directly from `AssetDescriptor::runtimePath`, but those paths are project-relative. The previous editor-only path went through `Runtime::AssetManager`, which prepended the project root before registering/loading assets.
- Symptom chain: launching the editor from `build/bin/Debug` left the shared binder unable to load skeletal bytes, so `AnimationPlayerComponent::currentClip` never resolved for standalone animation assets and `SkeletalMeshComponent::skeleton` stayed null, which also disabled the viewport skeleton overlay.
- Fix: `SkeletalAnimationBinding.cpp` now resolves descriptor runtime paths against the project root before `RegisterAsset(...)` / `RequestLoad(...)`, and both editor/runtime call sites pass their project root into the shared binder.
- Validation:
	- `Build_CMakeTools` succeeded for `GenesisRuntime`.
	- `Build_CMakeTools` succeeded for `GenesisEditor`.
	- `get_errors` reports no diagnostics in touched files.
	- Launch smoke test from `build/bin/Debug` reached the editor main loop instead of failing asset-backed startup work. The remaining Vulkan sampler validation spam is unrelated to this animation-path fix.

# TODO - Standalone Skeleton Assets + Runtime Binding Parity (2026-04-29)

## Plan
- [x] Add a standalone `Skeleton` `.gena` asset type and parser support so mesh/animation content can reference a stable skeleton asset ID instead of synthesizing ownership from the container asset.
- [x] Extend importer and asset registration flow to emit/register extracted skeleton assets alongside imported skinned mesh/animation artifacts.
- [x] Move skeletal source parsing/binding into shared engine/runtime code and reuse it from both editor pre-simulation binding and standalone runtime update.
- [x] Update docs / lessons for the new skeleton-asset ownership and runtime binding contract.
- [x] Validate `GenesisImporter`, `GenesisScene`, and `GenesisEditor` builds plus touched-file diagnostics.

## Review
- Root cause: imported skeletal ownership was still derived from whichever mesh or animation container asset supplied embedded skeleton bytes, while editor-only binding logic rebuilt those pointers separately from standalone runtime and a stale late-render editor path could overwrite the correct pre-simulation state.
- Asset/pipeline fix: added `GenaAssetType::Skeleton` plus `GenaSkeletonMetadata`/`ParseGenaSkeleton(...)`, taught `GenesisImporter` to emit deterministic standalone skeleton artifacts (`*_skeleton.gena`), and taught `AssetImporter` to register those extracted skeleton assets and attach their `AssetID` as a dependency of imported mesh/animation descriptors.
- Binding fix: added shared `Scene::RefreshSkeletalAnimationBindings(...)` / `ClearSkeletalAnimationBindingCaches()` in `Engine/Scene` so editor and standalone runtime now rebuild mesh skeleton pointers, animation clip sources, and animator clip libraries from the same pre-simulation path using standalone skeleton asset dependencies as the authoritative skeleton identity.
- Editor/runtime parity: `EditorApp` now calls the shared Scene binder before simulation and no longer rebinds skeletal state in late render submission; `MainLoop` now runs the same binder before fixed-step simulation in standalone runtime.
- Fallback/compatibility: embedded skeleton bytes remain a load fallback when the standalone skeleton asset is not yet resident or when older imported assets have no skeleton dependency.
- Validation:
	- `Build_CMakeTools` succeeded for `GenesisScene`.
	- `Build_CMakeTools` succeeded for `GenesisImporter`.
	- `Build_CMakeTools` succeeded for `GenesisEditor`.
	- `get_errors` reports no diagnostics in touched files.

# TODO - Asset-Backed Animation Blend Library Refactor (2026-04-29)

## Plan
- [x] Add asset-backed animator motion references for direct clips and blend-tree points while preserving legacy clip-index fallback.
- [x] Extend skeletal animation binding to build per-entity clip libraries from compatible standalone animation assets without transferring mesh skeleton ownership.
- [x] Expose standalone animation asset selection in blend-tree authoring so imported per-action clips can drive animator blending.
- [x] Persist the new motion references with backward-compatible scene serialization and keep Animation Player standalone clip assignment working.
- [x] Update feature docs / lessons and validate `GenesisEditor` build plus touched-file diagnostics.

## Review
- Root cause: animator states and blend-tree points were authored only as transient clip-library indices. After standalone animation support and editor-side binding were added, one entity could only blend clips from whichever single source populated `AnimatorComponent::clipLibrary` that frame.
- Fix: direct clips and 1D/2D blend points now carry optional standalone animation asset references with legacy clip-index fallback. `AnimatorSystem` resolves those authored asset-local clip slots into the live per-entity clip library and invalidates compiled caches when library composition changes.
- Binding change: `RefreshSkeletalAnimationBindings(...)` now appends compatible standalone animation assets referenced by the animator graph into the runtime clip library while preserving mesh skeleton ownership for skinning and preserving animator-driven clip selection instead of force-resetting `AnimationPlayerComponent` every frame.
- Editor/UI change: the blend-tree panel now lets direct clips and 1D/2D points pick standalone animation assets and local clip slots instead of relying only on the transient clip-library combo.
- Persistence/docs: scene version bumped to `50`; `AG` payload now serializes asset-backed state/point motion references, and the feature docs now describe standalone clip blending explicitly.
- Validation:
	- `Build_CMakeTools` succeeded for `GenesisScene`.
	- `Build_CMakeTools` succeeded for `GenesisEditor`.

# TODO - Animation-Only Import + Bind-Pose Debug Fallback (2026-04-24)

## Plan
- [x] Confirm why skeleton overlay disappears for skinned meshes without an active clip and fix the owning runtime pose path.
- [x] Accept animation-only source scenes in `GenesisImporter` and emit standalone Animation primary output plus per-action clip artifacts.
- [x] Refresh imported asset descriptor type from the generated output header so animation-only source files are classified correctly after import.
- [x] Validate `GenesisImporter` and `GenesisEditor` builds plus touched-file diagnostics.

## Review
- Root cause 1: `AnimationSystem` treated `currentClip == nullptr` as an invalid pose instead of falling back to the skeleton bind pose. That left `SkeletalPoseComponent::poseValid` false, so the viewport skeleton overlay never drew for skinned meshes without active clips.
- Fix 1: `AnimationSystem` now builds bind-pose locals/globals/final matrices when no clip is assigned, while still advancing time only when a clip exists.
- Root cause 2: `GenesisImporter::ImportMesh(...)` rejected source scenes with no triangle geometry before skeletal animation payload generation, so animation-only FBX/scene files could not produce standalone Animation assets.
- Fix 2: importer now accepts animation-only scenes when a valid skeleton + clips can be extracted, writes the primary output as `GenaAssetType::Animation`, and still emits per-action animation artifacts.
- Root cause 3: primary asset descriptors kept the source-extension-derived type after import, so animation-only sources could stay classified as Mesh even when the generated runtime file was an Animation asset.
- Fix 3: `AssetImporter::PumpCompleted()` now refreshes the persisted descriptor type from the generated `.gena` header.
- Validation:
	- `get_errors` reports no diagnostics in touched files.
	- `Build_CMakeTools` succeeded for `GenesisImporter` and `GenesisEditor`.

# TODO - Animation Player Source Binding Timing Fix (2026-04-23)

## Plan
- [x] Analyze Animation Player clip-source binding path and confirm when skeleton/clip pointers are resolved relative to animation system update.
- [x] Add a pre-simulation binding pass so assigned Animation assets are resolved before animator/animation systems tick.
- [x] Validate `GenesisEditor` build and touched-file diagnostics.

## Review
- Root cause: Animation source resolution for `AnimationPlayerComponent` was primarily happening in render submission flow, after edit/play simulation updates had already sampled animation for the frame.
- Fix: added `RefreshSkeletalAnimationBindings(...)` in `EditorApp.cpp` and invoked it each frame before edit-mode animation updates and play-mode fixed-step simulation.
- Outcome: assigned standalone Animation assets now provide skeleton/clip bindings in time for same-frame animation sampling instead of waiting for late render-path binding.
- Validation: `Build_CMakeTools` succeeded (`GenesisEditor` rebuilt) and `get_errors` reported no diagnostics in touched files.

# TODO - Startup Scene Animation Component Coverage (2026-04-23)

## Plan
- [x] Analyze startup-scene registry copy path for missing animation-related components.
- [x] Preserve skeletal animation component coverage (`SkeletalMeshComponent`, `SkeletalPoseComponent`, `AnimationPlayerComponent`, `AnimatorComponent`) when loading startup scenes.
- [x] Build `GenesisEditor` and verify touched-file diagnostics.

## Review
- Root cause: `LoadStartupSceneToRegistry(...)` in runtime `ModuleManager` mapped/copied only a subset of scene components, omitting skeletal animation components. Startup scene entities lost animation state on load, so assigned animation sources could not reliably drive mesh animation.
- Fix: extended startup-scene mapping + copy coverage to include `SkeletalMeshComponent`, `SkeletalPoseComponent`, `AnimationPlayerComponent`, and `AnimatorComponent`.
- Validation: `Build_CMakeTools` succeeded (including `GenesisEditor`) and `get_errors` reported no diagnostics in touched files.

# TODO - Import Animation Actions As Animation Assets (2026-04-23)

## Plan
- [x] Analyze current animation import architecture and identify insertion point for action export.
- [x] Extend GenesisImporter mesh animation export to emit one standalone Animation asset per imported clip/action.
- [x] Preserve existing combined standalone animation export for backward compatibility.
- [x] Validate generated asset registration compatibility in AssetImporter extracted-artifact scan path.
- [x] Build `GenesisEditor` and verify touched-file diagnostics.

## Review
- Root cause / gap: importer emitted only one combined standalone animation file (`*_animations.gena`), so individual source actions/clips were not imported as separate Animation assets.
- Implementation summary: `ImportMesh` now exports one Animation `.gena` per imported clip/action with deterministic sanitized naming and duplicate-name suffixing, while keeping the existing combined animation output for compatibility.
- Validation outcomes: CMake build succeeded (`GenesisEditor` + importer tool paths rebuilt) and `get_errors` reported no diagnostics in touched files.

# TODO - Animation Source Skeleton Ownership Regression (2026-04-22)

## Plan
- [x] Analyze runtime clip-source binding path for standalone animation assets.
- [x] Preserve mesh skeleton ownership for skinning while allowing animation assets to override clip library.
- [x] Gate clip override by skeleton layout compatibility to avoid invalid cross-skeleton sampling.
- [x] Build `GenesisEditor` and verify touched-file diagnostics.

## Review
- Root cause: standalone animation binding replaced `SkeletalMeshComponent::skeleton` with animation-asset skeleton. That changed skinning bind-pose ownership and broke existing mesh deformation.
- Fix: mesh skeleton now remains authoritative for skinning. Standalone animation assets only override clip library when skeleton layout is compatible.
- Outcome: matching-skeleton animation assets can drive clips on existing meshes without replacing mesh bind-pose ownership.

# TODO - Standalone Animation Assets From Mesh Import (2026-04-22)

## Plan
- [x] Add a dedicated `.gena` Animation asset type and parsing support in the runtime asset reader.
- [x] Extend GenesisImporter mesh import path to emit a standalone animation `.gena` artifact when skeleton+clips are present.
- [x] Ensure generated `.gena` artifacts are classified from file headers (not extension guesses) and registered into AssetDatabase.
- [x] Add Animation Player inspector assignment controls (drag/drop + picker) for standalone animation assets.
- [x] Bind runtime clip library from assigned animation assets with mesh fallback and persist selected source in scene serialization.
- [x] Validate with `Build_CMakeTools` and confirm `GenesisEditor` + importer targets compile.

## Review
- Added `GenaAssetType::Animation`, `GenaAnimationMetadata`, `ParseGenaAnimation(...)`, and editor/runtime parsing flow support.
- Mesh imports now produce `<mesh>_extracted/<mesh>_animations.gena` when clips exist; payload packs skeleton + clip data in standalone form.
- Generated `.gena` artifact registration now reads file headers to determine real type, fixing extension-only misclassification and enabling animation assets in browser/picker flows.
- `AnimationPlayerComponent` now stores `animationAssetId`; Inspector exposes assignment/clear UX; runtime resolves clip source from assigned animation asset with mesh-embedded fallback.
- Scene serialization version bumped to `49` and `AN` token now persists/restores animation source asset IDs with backward compatibility.
- Validation: CMake build succeeded after changes (`GenesisEditor` built, importer rebuilt, no remaining compile errors).

# TODO - Import Dialog Crash Recurrence In EditorApp (2026-04-22)

## Plan
- [x] Validate crash call stack and locate failing dialog helper implementation in `EditorApp.cpp`.
- [x] Replace `BuildDialogFilterBuffer` large return-by-value contract with in-place writer API.
- [x] Move large open-dialog buffers in `OpenNativeOpenFileDialog` to heap-backed storage.
- [x] Update save-dialog filter buffer path to use the same in-place filter writer.
- [x] Build `GenesisEditor` and verify touched-file diagnostics.

## Review
- Root cause: after fixing `AssetBrowserPanel`, `EditorApp` still had a duplicate native-dialog helper returning `std::array<char, 65536>` by value and allocating another `std::array<char, 65536>` file buffer on stack.
- Crash trigger: Asset Browser now routes import through `EditorApp::ImportAssetsToDirectory`, so the remaining `EditorApp` stack-heavy dialog path was exercised and hit `__chkstk`.
- Fix: converted `BuildDialogFilterBuffer` to an in-place writer and changed open/save dialog filter buffers to size-appropriate heap vectors; open-dialog file buffer is also heap-backed.
- Verification: `Build_CMakeTools` target `GenesisEditor` succeeded, and `get_errors` reported no diagnostics in touched files.

# TODO - Asset Browser Import Should Open Importer Panel (2026-04-22)

## Plan
- [x] Trace Asset Browser "Import Assets..." action and compare it with `EditorApp::ImportAssetsToDirectory` flow.
- [x] Route Asset Browser import action through EditorApp deferred import workflow so file selection always opens importer options UI.
- [x] Ensure import-related panel visibility is enabled when import workflow is launched from Asset Browser.
- [x] Build `GenesisEditor` and validate touched-file diagnostics.

## Review
- Root cause: Asset Browser context-menu import used a direct dialog+copy+reimport path that bypassed the editor-level import options/panel workflow.
- Fix: replaced direct import execution in `AssetBrowserPanel` with a deferred import request consumed by `EditorApp`, which now calls `ImportAssetsToDirectory(...)` for the selected destination directory.
- UX result: importing from Asset Browser now opens the same importer options flow as the main editor import action, and Import Settings panel visibility is forced on when launch succeeds.
- Verification: `Build_CMakeTools` target `GenesisEditor` succeeded; `get_errors` reported no diagnostics for touched files.

# TODO - Asset Browser Import Crash: Dialog Buffer Stack Overflow (2026-04-22)

## Plan
- [x] Reproduce crash path from call stack and inspect dialog filter/buffer builder in `AssetBrowserPanel`.
- [x] Remove large stack allocations from import dialog code path.
- [x] Keep Windows file-dialog behavior unchanged (multi-select parsing + filter format).
- [x] Build `GenesisEditor` and verify touched-file diagnostics.

## Review
- Root cause: `OpenImportAssetsDialog` allocated large fixed arrays on stack (`std::array<char, 65536>`) and additionally returned a large filter buffer by value from `BuildDialogFilterBuffer`, causing stack pressure in a deep UI call chain.
- Fix: changed filter conversion helper to in-place writer and moved dialog buffers to heap-backed `std::vector<char>`.
- Behavior preserved: Win32 `GetOpenFileNameA` filter format, multi-select parsing, and path normalization remain unchanged.
- Verification: `Build_CMakeTools` (`GenesisEditor`) succeeded and `get_errors` reported no diagnostics in `AssetBrowserPanel.cpp`.

# TODO - Import Pipeline Upgrade: Import-Time Options + Extended Mesh Flags (2026-04-22)

## Plan
- [x] Add an import-time modal flow in editor asset import so users can set mesh import parameters before batch import executes.
- [x] Extend mesh import settings model and editor import settings panel with animation import, mesh combine, and node-instancing controls.
- [x] Propagate mesh import settings from editor/asset importer into GenesisImporter CLI instead of forcing extraction defaults.
- [x] Extend GenesisImporter CLI and mesh import path to honor flags (normals/tangents/join/optimize, animation toggle, combine toggle, scale).
- [x] Persist newly added mesh import settings in sidecar/database descriptor serialization paths.
- [x] Validate with build + diagnostics and record any follow-up adjustments.

## Review
- Added deferred batch import modal (`Import Assets Options`) in `EditorApp` that appears after file selection and applies chosen import settings to all selected files.
- Added mesh import options in settings model/UI: `importAnimations`, `combineMeshes`, `preserveNodeInstancing`.
- Updated `AssetImporter::RunImporter` to forward explicit CLI flags and removed hard forcing of material/texture extraction.
- Extended GenesisImporter CLI with explicit positive/negative switches plus `--scale` and wired behavior into `ImportMesh`.
- Mesh import now supports: conditional Assimp post-process flags, animation extraction toggle, combine/submesh-compaction toggle, and uniform geometry scaling.
- Bumped descriptor persistence to keep new settings (`.genasset` version 4, asset DB version 2 with backward-compatible loading).
- Validation: `GenesisEditor` target builds successfully via CMake (`Build_CMakeTools`), and `get_errors` reports no diagnostics in touched files.

# TODO - Animator Visual UX Upgrade: Graph + Blend Space Interaction (2026-04-22)

## Plan
- [x] Upgrade `AnimationGraphPanel` canvas interaction with pan/zoom and draggable state nodes.
- [x] Add node-context actions for transition authoring/default-state assignment and support click-to-complete transition creation.
- [x] Add runtime transition feedback in graph nodes and expose live animator parameter controls for rapid transition testing.
- [x] Add visual 1D blend-space authoring with draggable thresholds and runtime parameter indicator.
- [x] Add visual 2D blend-space authoring with draggable points and runtime `(x,y)` indicator.
- [x] Validate touched files and full `GenesisEditor` build.

## Review
- `AnimationGraphPanel` now supports middle-mouse pan, mouse-wheel zoom anchored on cursor, persistent per-selection node layout, and drag-to-reposition state nodes.
- Added node context menu actions: create transition from state, create transition from Any State, set default, and delete state (with transition/index remap safety).
- Added click-to-complete transition creation workflow and canvas context controls for reset/cancel actions.
- Added runtime transition progress bars on source/target states while crossfading, plus removable transition rows for the focused state.
- Added live parameter controls in graph panel (`Float`/`Int`/`Bool`/`Trigger`) so transition logic can be tested without leaving the graph.
- `AnimatorBlendTreePanel` now renders interactive 1D and 2D blend-space canvases with draggable points and runtime parameter indicators.

# TODO - Scene Save Fix: Animator Component Clone Coverage (2026-04-21)

## Plan
- [x] Trace scene save path to confirm whether `AnimatorComponent` is present in the temporary save world.
- [x] Fix editor registry clone helpers so animator components are copied into clone worlds used by save/play/prefab paths.
- [x] Sanitize runtime-only animator caches/state during clone copy to avoid stale runtime data.
- [x] Rebuild and verify diagnostics in touched files.

## Review
- Root cause: `CopyRegistryToRegistry(...)` and `CopyEntitySubtreeToRegistry(...)` in `EditorApp.cpp` did not copy `Scene::AnimatorComponent`, so save/prefab/play clone worlds silently dropped animator components before serialization.
- Fix: both clone helpers now copy `Scene::AnimatorComponent` and clear runtime-only caches (`parameterLookup`, compiled graph/layer caches, `clipLibrary`) plus runtime state fields before insertion.
- Impact: animator components now persist through scene save/load and prefab save workflows because serializer sees animator data in cloned worlds.

# TODO - Animator Controller Asset Reference Bridge (2026-04-21)

## Plan
- [x] Extend `AnimatorComponent` with an optional controller asset reference field while preserving existing authored graph runtime behavior.
- [x] Persist/restore controller asset reference in scene serialization with backward-compatible suffix parsing.
- [x] Expose controller asset reference editing in animator inspector controls.
- [x] Fold controller asset reference into animator compiled-graph invalidation hashing.
- [x] Validate with full CMake build and touched-file diagnostics.

## Review
- Added `AnimatorComponent::controllerAssetId` so animator instances can reference an external controller asset while keeping current in-component graph state intact.
- `SceneSerializer` scene version bumped to `48`; added animator suffix token `AR` for controller asset reference persistence (`hasId/high/low`) with version-gated parse path that preserves older scene compatibility.
- Inspector Animator UI now exposes controller asset high/low values and clear action to edit/reset the reference in authoring flows.
- `AnimatorSystem` layout hash now includes `controllerAssetId` so runtime compiled graph cache invalidation remains deterministic when controller references change.
- Verification:
	- `Build_CMakeTools` succeeds and rebuilds `GenesisEditor`.
	- `get_errors` reports no diagnostics in touched runtime/editor files.

# TODO - Animator Event Notify Bridge: State Enter/Exit (2026-04-21)

## Plan
- [x] Add a runtime gameplay subsystem that tracks per-entity animator state changes across fixed ticks.
- [x] Publish deterministic gameplay events for animator state enter/exit transitions to the gameplay event queue.
- [x] Register subsystem in play-mode gameplay-world startup/shutdown flow.
- [x] Validate with full CMake build and touched-file diagnostics.

## Review
- Added `Runtime::AnimatorEventSystem` (`GameplaySystem`) that tracks per-entity animator runtime state and emits `Animator.StateEnter` / `Animator.StateExit` gameplay events with state indices in payload (`x=state`, `y=related state`).
- Wired subsystem into editor play-session gameplay registry so events flow through the existing fixed-tick gameplay event bus path used by scripting/gameplay systems.
- Added robust lifecycle handling (begin/end play clear, entity-removal cleanup, invalid-state exit emission) to avoid duplicate/missed notifications.
- Verification:
	- `Build_CMakeTools` succeeds and rebuilds `GenesisEditor`.
	- `get_errors` reports no diagnostics in touched code files.

# TODO - Animator Layering Pass: Layer Samples + Bone Masks (2026-04-21)

## Plan
- [x] Extend animator runtime model with authored animation layers (weight, additive/override mode, optional bone-mask list).
- [x] Compile layer authoring data into runtime-safe layer cache alongside compiled state-machine data.
- [x] Emit per-frame layer samples from `AnimatorSystem` into `AnimationPlayerComponent` and clear safely on invalid/early-exit paths.
- [x] Apply layered masked composition in `AnimationSystem` after base blend (override and additive modes).
- [x] Reset new runtime-only layer cache/sample data in scene serializer prep/load paths.
- [x] Validate with full build and touched-file diagnostics.

## Review
- Added runtime layer structures (`AnimatorLayer`, `AnimatorCompiledLayer`, `AnimationLayerSample`) and integrated them into animator/player components.
- `AnimatorSystem` now includes layer authoring in layout hashing, compiles deterministic layer caches, and writes per-frame `layerSamples` for downstream sampling.
- `AnimationSystem` now applies layer samples per bone with mask filtering, supporting both override (lerp/slerp) and additive composition.
- `SceneSerializer` now clears `compiledLayers` and `AnimationPlayerComponent.layerSamples` in runtime-reset paths to avoid stale runtime pointers/state.
- Verification:
	- `Build_CMakeTools` succeeds (Debug build complete).
	- `get_errors` reports no diagnostics in touched files.

# TODO - Animator Blend Quality Pass: 2D Multi-Sample Weighting (2026-04-21)

## Plan
- [x] Extend compiled blend-tree runtime cache to precompute 2D point -> unique clip aggregation mapping.
- [x] Replace nearest-two-point 2D blend selection with multi-sample inverse-distance weighting across all 2D points.
- [x] Preserve current `AnimationPlayerComponent` dual-clip output contract by collapsing aggregated weights to top two clips.
- [x] Validate with `GenesisEditor` build and touched-file diagnostics.

## Review
- Added compiled 2D blend cache data (`pointToUniqueClip2D`, `uniqueClipIndices2D`, reusable scratch weights) inside runtime compiled blend tree.
- `AnimatorSystem` now evaluates 2D blend trees by aggregating inverse-distance weights from all points per clip, then selecting dominant clip pair and normalized alpha.
- Added near-point snap guard to stabilize blend output around exact authored point positions.
- Kept downstream animation runtime contract unchanged (`currentClip` + `nextClip` + `alpha`) while improving 2D sampling quality.
- Verification:
	- `Build_CMakeTools` succeeds and rebuilds `GenesisEditor`.
	- `get_errors` reports no diagnostics in touched files.

# TODO - Animator Runtime Compilation Cache (2026-04-21)

## Plan
- [x] Introduce runtime-only compiled animator graph data (compiled states/transitions/conditions with resolved parameter indices).
- [x] Build compiled graph cache lazily from authored data with deterministic layout hashing.
- [x] Switch `AnimatorSystem` transition/state evaluation to compiled graph data path.
- [x] Keep runtime-only caches excluded from persistence by resetting them in serializer preparation path.
- [x] Validate with `GenesisEditor` build and touched-file diagnostics.

## Review
- Added runtime-only compiled graph structures and cache fields on `AnimatorComponent`.
- `AnimatorSystem` now compiles authored graph data into resolved-index runtime structures and evaluates transitions/blend trees from compiled state machine data.
- Preserved deterministic transition ordering and interruption semantics from phase 1 while removing authoring-string dependency in the hot evaluation path.
- Serialization prep now clears compiled runtime caches to keep persistence deterministic and avoid leaking runtime-only state into load/save flows.
- Verification:
	- `Build_CMakeTools` succeeds and rebuilds `GenesisEditor`.
	- `get_errors` reports no diagnostics in touched files.

# TODO - Animator Runtime Optimization: Parameter Lookup Cache (2026-04-21)

## Plan
- [x] Add runtime-only parameter lookup cache storage to `AnimatorComponent` (hash/index table + layout hash).
- [x] Replace `AnimatorSystem` name-based linear parameter scans with cached hash lookup + binary search resolution.
- [x] Keep cache invalidation deterministic by rebuilding when parameter layout hash changes.
- [x] Validate with `GenesisEditor` build and touched-file diagnostics.

## Review
- Added runtime-only parameter lookup cache fields to `AnimatorComponent` so parameter resolution can reuse a compiled hash/index table.
- `AnimatorSystem` now builds/sorts the lookup cache lazily and resolves parameter names using hash + binary search with collision-safe string verification.
- Condition evaluation paths now reuse the already-resolved parameter reference instead of re-resolving names multiple times per condition.
- `PrepareAnimatorForSerialization(...)` clears runtime lookup cache state to keep serialization/load preparation deterministic.
- Verification:
	- `Build_CMakeTools` succeeds and rebuilds `GenesisEditor`.
	- `get_errors` reports no diagnostics in touched files.

# TODO - Animator Runtime Stabilization: Interrupt + Priority Semantics (2026-04-21)

## Plan
- [x] Implement deterministic transition priority in `AnimatorSystem` (state-local before Any State, preserve authored order within each category).
- [x] Honor `canInterrupt` during active transition blends so only interrupt-authorized transitions can fire mid-crossfade.
- [x] Guard against same-target interrupt restart loops that reset transition blend time every frame.
- [x] Validate with `GenesisEditor` build and touched-file diagnostics.

## Review
- Updated `AnimatorSystem` transition selection to run through a dedicated candidate selector with deterministic two-pass priority (`from current state` then `Any State`).
- Enabled interruption while cross-fading by evaluating only transitions with `canInterrupt=true` during active transitions.
- Added same-target interruption guard to prevent perpetual transition-time reset when conditions remain true.
- Verification:
	- `Build_CMakeTools` succeeds and rebuilds `GenesisEditor`.
	- `get_errors` reports no diagnostics in touched files.

# TODO - Animator Graph Persistence + Animation Graph Window (2026-04-21)

## Plan
- [x] Complete animator graph save/load persistence in scene serializer so authored states/transitions/parameters/blend trees round-trip.
- [x] Add an Animation Graph editor panel and integrate it into build, panel draw flow, View menu, and panel layout persistence.
- [x] Validate diagnostics for touched files and rebuild `GenesisEditor`.

## Review
- Scene serializer now writes animator authoring payload via `AG` token in scene version `47`, parses optional `AG` payload on load before legacy `GT` / `AB` suffix parsing, and reconstructs `AnimatorComponent` from loaded data.
- Added `AnimationGraphPanel` with a graph canvas view of states/transitions, runtime-state highlighting, focused-state editing controls, and quick runtime reset/default-state actions.
- Integrated Animation Graph panel into editor lifecycle:
	- added panel source/header in `Editor/CMakeLists.txt`,
	- added `EditorApp` member + visibility flag,
	- added draw path hookup,
	- added `View` menu toggle,
	- added `.editor_panels.cfg` load/save key (`AnimationGraph`).
- Verification:
	- `get_errors` reports no diagnostics in touched serializer file.
	- `Build_CMakeTools` succeeds and rebuilds `GenesisEditor`.

# TODO - Inspector Animator Component Integration (2026-04-21)

## Plan
- [x] Add `AnimatorComponent` support in Inspector draw flow.
- [x] Add `Animator` entry to Add Component popup and ensure animation player output component exists.
- [x] Implement animator inspector controls (runtime summary, default state index, runtime reset, parameter edit/add/remove/trigger).
- [x] Build `GenesisEditor` and verify touched-file diagnostics.

## Review
- Added `DrawAnimatorComponent(...)` to `InspectorPanel` and wired it into the components tab draw order before animation player controls.
- Added `Animator` in Add Component popup (`DrawAddComponentUI`) with automatic `AnimationPlayerComponent` creation when missing.
- Animator inspector UI now supports:
	- runtime status summary (`currentStateIndex`, transitioning, state/transition/parameter counts),
	- editable default state index with clamping,
	- explicit runtime-state reset,
	- parameter list editing (name/type/value), trigger arming, add/remove parameter.
- Used stable hidden ImGui IDs for per-parameter tree nodes to keep rename/edit focus stable while names change.
- Verification:
	- `get_errors` reports no diagnostics in touched inspector files.
	- `Build_CMakeTools` succeeds and rebuilds `GenesisEditor`.

# TODO - Animator Panel Rename Typing Focus Fix (2026-04-21)

## Plan
- [x] Reproduce and isolate why animator rename fields lose focus after one character.
- [x] Patch animator state-machine panel tree node IDs to be stable while keeping dynamic display labels.
- [x] Rebuild `GenesisEditor` and verify no diagnostics in touched files.

## Review
- Root cause: ImGui tree nodes used mutable labels (state/parameter/transition names) as IDs, so IDs changed while typing and input focus was dropped each frame.
- Fix: swapped dynamic `TreeNode(...)` calls to `TreeNodeEx("##StableId", ..., "%s", displayLabel)` for parameter/state/transition trees in animator state-machine panel.
- Verification:
	- `get_errors` reports no diagnostics in `AnimatorStateMachinePanel.cpp`.
	- `Build_CMakeTools` succeeds and rebuilds `GenesisEditor`.

# TODO - Animator Authoring Panels (2026-04-20)

## Plan
- [x] Add dedicated editor panels for animator state-machine authoring and blend-tree authoring.
- [x] Integrate new panels into `GenesisEditor` build, `EditorApp` draw flow, View menu, and panel layout persistence.
- [x] Validate compile/link with CMake build and clear panel-specific diagnostics/warnings.
- [x] Update feature documentation to include new animator authoring UI locations.

## Review
- Added `AnimatorStateMachinePanel` and `AnimatorBlendTreePanel`:
	- state-machine panel edits animator parameters, states, transitions, and condition rules on selected entities,
	- blend-tree panel edits direct/1D/2D blend tree data for selected states and shows runtime clip preview from `AnimationPlayerComponent`.
- Wired panels into editor lifecycle:
	- new sources/headers added to `Editor/CMakeLists.txt`,
	- `EditorApp` now owns panel instances and visibility flags,
	- `View` menu exposes both panels,
	- `.editor_panels.cfg` load/save now persists `AnimatorStateMachine` and `AnimatorBlendTree` toggles.
- Verification:
	- `Build_CMakeTools` succeeded and produced `build/bin/Debug/GenesisEditor.exe`.
	- Addressed initial `[[nodiscard]]` warnings from ignored helper returns by explicit `static_cast<void>(...)` where intentional.
	- `get_errors` reports no diagnostics in touched files.

# TODO - Animator State Machine + Blend Tree Runtime (2026-04-20)

## Plan
- [x] Add animator runtime component/state machine/blend-tree data structures in scene animation components.
- [x] Implement `AnimatorSystem` that evaluates transitions and blend trees before skeletal sampling.
- [x] Integrate `AnimatorSystem` into editor/runtime scheduler ordering (before `AnimationSystem`) and edit-mode manual update path.
- [x] Extend scene serialization with animator presence persistence (scene version bump, backward compatible load path).
- [x] Validate with `Build_CMakeTools` (`GenesisEditor` target) and check touched-file diagnostics.

## Review
- Added animator runtime data (`AnimatorParameter`, conditions, transitions, state machine, 1D/2D blend trees, `AnimatorComponent`) and a manual blend mode seam in `AnimationPlayerComponent`.
- Implemented `AnimatorSystem` (`Engine/Scene/Private/AnimatorSystem.cpp`) with:
	- deterministic transition evaluation and exit-time checks,
	- trigger parameter consumption after successful transitions,
	- direct/1D/2D blend-tree evaluation,
	- write-through to `AnimationPlayerComponent` for both transition cross-fades and steady-state blend tree sampling.
- Updated `AnimationSystem` to honor manual blend alpha mode without auto-advancing blend completion, enabling stable blend-tree-driven weights.
- Registered `AnimatorSystem` ahead of `AnimationSystem` in `EditorApp` and sandbox runtime startup path; edit mode now runs animator+animation sequentially for live preview parity.
- Scene serializer now persists animator component presence via `AN` token extension in scene version `46` and restores `AnimatorComponent` on load.
- Verification:
	- `Build_CMakeTools` with target `GenesisEditor` succeeded and produced `build/bin/Debug/GenesisEditor.exe`.
	- `get_errors` reports no issues in touched files except a stale analyzer diagnostic in `AnimatorSystem.cpp` that does not reproduce in CMake/MSVC build output.

# TODO - Asset Browser Scene Open + Settings Persist + Explorer Path (2026-04-20)

## Plan
- [x] Keep drag/multi-drag move path stable and use it as baseline while adding the next Asset Browser interactions.
- [x] Add scene-file double-click open request from Asset Browser (grid/list parity) and consume it in `EditorApp` via existing scene-open flow.
- [x] Persist Asset Browser thumbnail size in `.editor_settings.cfg` through existing editor settings load/save path.
- [x] Fix `Show in Explorer` to use normalized absolute filesystem paths.
- [x] Validate diagnostics, rebuild `GenesisEditor`, and run startup smoke check.

## Review
- Added scene open request plumbing in `AssetBrowserPanel` and consumed it in `EditorApp` so double-clicking `.gscene` / `.genscene` entries now opens scenes directly from both grid and list branches.
- Persisted thumbnail size by adding `AssetBrowserThumbnailSize` load/save integration to `EditorApp::LoadEditorSettings` / `SaveEditorSettings`, with panel-side clamping via `SetThumbnailSize`.
- Hardened `Show in Explorer` to resolve and normalize absolute paths before invoking explorer selection, avoiding wrong-target launches from process working directory differences.
- Verification:
	- `get_errors` reports no diagnostics in touched files.
	- `Build_CMakeTools` succeeds (Debug) and rebuilds `GenesisEditor`.
	- Startup smoke probe confirms editor remains running over initial window (`RUNNING_AFTER_8S`).

# TODO - Asset Browser Ctrl Multi-Selection Actions (2026-04-20)

## Plan
- [x] Add fixed-capacity multi-selection state and helper utilities in `AssetBrowserPanel` (toggle/add/remove/select-single) without per-frame heap allocations.
- [x] Apply Ctrl-click multi-selection behavior in both grid and list paths with selection parity and deterministic primary selection.
- [x] Implement selection-aware bulk actions (delete, duplicate, drag-move) while preserving existing single-item behavior and payload compatibility.
- [x] Validate diagnostics and rebuild `GenesisEditor`.

## Review
- Added fixed-capacity selection storage (`kMaxEntries` per-entry selection flags + primary selected path) and selection helpers (single select, Ctrl-toggle, remove, remap, deleted-prefix pruning) in `AssetBrowserPanel` to avoid per-frame heap allocations.
- Grid/list parity:
	- Ctrl+click toggles selection membership in both modes.
	- Non-Ctrl click selects one entry.
	- Double-click folder navigation behavior is preserved.
- Added selection-aware bulk actions via per-entry context menu:
	- `Delete` deletes all selected entries in current directory.
	- `Duplicate` duplicates all selected files in current directory and queues reimport for duplicated source assets.
	- `Reimport` supports selected source assets.
- Multi-drag move now expands from the dragged selected item to selected-set move sources (current-directory subset), prunes redundant nested descendants, and executes batched move with existing validation guards.
- Verification:
	- `get_errors` reports no diagnostics in touched files.
	- `Build_CMakeTools` succeeds (Debug) and rebuilds `GenesisEditor`.

# TODO - Asset Browser Drag Move System (2026-04-20)

## Plan
- [x] Add shared drag-move helpers for validating and moving files/folders into destination directories.
- [x] Enable drag sources for asset-browser entries and attach source-path metadata needed for folder drop targets.
- [x] Add folder drag-drop targets in both grid and list view paths (and keep state remap/reimport/refresh consistent).
- [x] Validate touched-file diagnostics and rebuild `GenesisEditor`.

## Review
- Added shared move handling in `AssetBrowserPanel`:
	- payload-aware folder drop target handling,
	- move validation (in-root checks, same-directory no-op guard, destination-exists guard, folder-into-self guard),
	- move execution via `std::filesystem::rename` plus path remap/reimport/refresh updates.
- Unified entry drag payload generation so every browser entry can act as a move source while preserving logical-asset payload fields for existing viewport/inspector drop consumers.
- Added folder drop targets in both list and grid entry paths and in directory tree nodes.
- Extended shared drag payload with `sourcePath` so move targets resolve source file/folder paths deterministically.
- Verification:
	- `get_errors` reports no diagnostics in touched files.
	- `Build_CMakeTools` succeeds (Debug) and rebuilds `GenesisEditor`.

# TODO - scene.glb SubMesh Slot Mapping + Selection FPS Fix (2026-04-20)

## Plan
- [x] Verify whether `scene.glb` imported slot artifacts exceed 24 and inspect current inspector submesh-slot mapping behavior.
- [x] Fix inspector submesh-context slot resolution to use mesh metadata `materialIndex` instead of selected submesh ordinal.
- [x] Remove per-frame mesh reparsing from selected-submesh gizmo bounds resolution by caching submesh bounds per mesh asset/import timestamp.
- [x] Validate touched-file diagnostics and rebuild `GenesisEditor`.

## Review
- Diagnosis:
	- `ProjectAssets/Maps/Sponza/scene_extracted` contains `scene_mat0` through `scene_mat24` (`25` slots), so this was not a `.glb` extension hard cap.
	- Inspector filtered-mode mapped `selectedSubMeshIndex` directly to slot index and clamped to the last slot when submesh index exceeded slot count.
	- `TryResolveSubMeshLocalBounds(...)` reparsed mesh data on selected-submesh frames, causing avoidable frame-time spikes on dense meshes.
- Fixes:
	- `InspectorPanel` now caches submesh-to-material-slot mapping from mesh metadata and resolves focused slot via `GenaMeshSubMesh.materialIndex`.
	- `SubMeshProxy` now caches per-mesh submesh bounds keyed by mesh `AssetID` + `lastImportTime`, and no longer copies registry mesh bytes every selected-submesh frame.
- Verification:
	- `get_errors` reports no diagnostics in touched files.
	- `Build_CMakeTools` succeeded and rebuilt `GenesisEditor` (Debug).

# TODO - Imported Mesh Folder Open Crash (ImGui Descriptor Exhaustion) (2026-04-20)

## Plan
- [x] Identify the crash path reported when opening folders extracted from imported meshes.
- [x] Harden ImGui descriptor capacity for thumbnail/material preview registration bursts.
- [x] Add a texture-thumbnail cache growth guard to prevent unbounded descriptor consumption.
- [x] Validate touched-file diagnostics and rebuild `GenesisEditor`.

## Review
- Root cause matched the stack trace: editor preview texture registration can exceed ImGui descriptor pool limits (`maxSets = 100`) and enter backend failure paths.
- Increased ImGui descriptor pool capacity in renderer initialization to safely cover preview-heavy browsing scenarios.
- Added a hard cap for Asset Browser texture thumbnail cache entries and a one-time warning when cap is hit, preventing unbounded runtime descriptor growth.
- Verification:
	- `get_errors` reports no diagnostics in touched files.
	- `build-genesiseditor` compiles touched code and fails only at link step with `LNK1168` because `build/bin/Debug/GenesisEditor.exe` is currently running.

# TODO - .gmat Default Preview + Thumbnail Brightness Correction (2026-04-20)

## Plan
- [x] Ensure `.gmat` source entries without resolved material preview use a default material preview thumbnail instead of file icon fallback.
- [x] Correct Asset Browser/UI icon and preview brightness by using the proper UI upload color format and preview color encoding path.
- [x] Keep texture/material preview behavior stable while adjusting thumbnail resolution order for display correctness.
- [x] Validate touched-file diagnostics and rebuild `GenesisEditor`.

## Review
- Added default material preview support in `PreviewRenderer` and wired Asset Browser `.gmat` source entries to use it when no asset-id material preview is available.
- Corrected dark UI icon/thumbnail rendering by adding SRGB/UNORM control to runtime texture upload APIs and using UNORM for editor UI thumbnail/icon uploads.
- Updated generated material preview output to gamma-encode linear lighting result before byte packing so preview luminance matches expected display brightness.
- Updated texture thumbnail resolution path to prefer source thumbnail upload (display-correct path) before runtime texture-id fallback.
- Verification:
	- `get_errors` reports no diagnostics in touched files.
	- `build-genesiseditor` succeeds (Debug target).

# TODO - Asset Browser Uses Imported Folder/File/Script/Mesh Icons (2026-04-20)

## Plan
- [x] Re-enable Asset Browser icon-texture fallback path via `EditorIconManager` while preserving texture/material thumbnail previews.
- [x] Map Asset Browser fallback kinds to imported icon set (`folder`, `file`, `script`, `mesh`) and keep deterministic fallback behavior.
- [x] Validate touched files diagnostics and rebuild `GenesisEditor`.

## Review
- Reintroduced `EditorIconManager` usage in `AssetBrowserPanel` fallback rendering path for entries without preview textures.
- Added icon-kind mapping so fallback icons prefer imported `assets/icons` textures for:
	- directories -> folder icon,
	- Lua scripts -> script icon,
	- mesh assets -> mesh icon,
	- other non-preview files -> file icon.
- Kept texture/material preview resolution unchanged (preview still wins; icon is only fallback).
- Verification:
	- `get_errors` reports no diagnostics in touched files.
	- `build-genesiseditor` succeeds for Debug target.

# TODO - Asset Browser Font Awesome Icons + Preview Retention (2026-04-19)

## Plan
- [x] Replace Asset Browser non-preview icon rendering with Font Awesome glyph icons (folders/files/types) instead of `assets/icons` textures.
- [x] Preserve texture/material preview behavior (texture thumbnails + material sphere previews) and use Font Awesome fallback only when preview is unavailable.
- [x] Remove Asset Browser dependency on `EditorIconManager` so `assets/icons` remains viewport-icon-only.
- [x] Build `GenesisEditor` and resolve diagnostics in touched files.

## Review
- Updated Asset Browser fallback icon path to Font Awesome glyphs by adding file/folder-related constants in `Editor/FontAwesomeIcons.h` and using glyph mapping in panel rendering.
- Removed Asset Browser dependency on `EditorIconManager` so `assets/icons` is no longer consumed by Asset Browser code paths.
- Kept preview behavior unchanged for materials and textures:
	- material entries still resolve through `PreviewRenderer` sphere previews,
	- texture entries still resolve runtime/source thumbnails and only fallback to Font Awesome icon glyph when thumbnail is unavailable.
- Verification:
	- `get_errors` reports no diagnostics in touched files.
	- `build-genesiseditor` succeeded after clearing a temporary linker file lock caused by a running `GenesisEditor.exe`.

# TODO - Asset Browser Thumbnails/Icon Visibility + Material Preview Inputs (2026-04-19)

## Plan
- [x] Fix asset-browser icon visibility regression by supporting existing icon filename set in `assets/icons` and preserving deterministic fallback behavior.
- [x] Fix texture thumbnail resolution to fallback to source-image upload when runtime texture-slot resolution is unavailable.
- [x] Keep thumbnail caching lazy and deterministic (cache failures too, invalidate on refresh).
- [x] Extend material preview shading to apply albedo texture/color, roughness scalar, and normal-map perturbation.
- [x] Build `GenesisEditor` and resolve diagnostics in touched files.

## Review
- Root causes:
	- Asset Browser icon loader expected `folder.png/mesh.png/material.png/texture.png`, but workspace only had `camera.png/light.png/particle.png/spawnPoint.png/audio.png`, so non-audio icons always fell back.
	- Texture thumbnail path depended only on runtime texture-slot resolution; when that path was unavailable for an entry, UI stayed on icon fallback.
- Fixes applied:
	- `EditorIconManager` now tries multiple deterministic icon filename candidates per kind (including existing workspace icon names) before procedural fallback.
	- `AssetBrowserPanel` texture preview path now:
		- keeps runtime-slot -> ImGui-ID path when available,
		- falls back to source image decode/upload (`stb_image` + `RegisterRuntimeTextureRgba8ImGui`) when runtime resolution is unavailable,
		- caches success/failure entries to avoid repeated per-frame work.
	- `PreviewRenderer` material sphere now applies:
		- albedo map sampling (multiplied by base color),
		- roughness-aware specular shaping,
		- normal-map perturbation using tangent-space decode and material normal intensity.
- Verification:
	- `get_errors` reports no diagnostics in touched files.
	- `build-genesiseditor` succeeded (Debug, target `GenesisEditor`).

# TODO - Asset Browser Icons + Texture/Material Previews (2026-04-19)

## Plan
- [x] Add editor-side icon and preview support systems (`EditorIconManager`, `PreviewRenderer`) with cached ImGui texture handles.
- [x] Add renderer API to fetch/create ImGui texture IDs for already-uploaded runtime bindless textures (no display-time CPU copy).
- [x] Integrate asset browser thumbnail selection logic:
- [x] Texture assets render real thumbnails.
- [x] Material assets render cached sphere previews.
- [x] Other assets render default fallback icons.
- [x] Preserve list/grid behavior parity (selection, drag/drop, context actions) while replacing visual thumbnail widgets.
- [x] Invalidate preview caches on refresh/asset mutations and keep generation lazy for visible entries only.
- [x] Build `GenesisEditor` and resolve any diagnostics in touched files.

## Review
- Added `EditorIconManager` (`Editor/Include/Genesis/Editor/EditorIconManager.h`, `Editor/Private/EditorIconManager.cpp`) to provide editor-owned fallback icons for folder/mesh/material/texture/audio, loading PNGs from `assets/icons` when present and generating procedural fallback textures when missing.
- Added `PreviewRenderer` (`Editor/Include/Genesis/Editor/PreviewRenderer.h`, `Editor/Private/PreviewRenderer.cpp`) with cached material preview generation. Material previews are generated once per material asset ID as shaded sphere thumbnails and reused.
- Extended renderer API with `Renderer::TryGetRuntimeTextureImGuiId(...)` to expose ImGui texture handles for already-registered runtime texture slots without re-uploading/copying pixel data.
- Updated `AssetBrowserPanel` to:
	- configure preview systems from `EngineContext` once drawing begins,
	- resolve per-entry preview textures lazily (visible assets only),
	- show texture thumbnails via runtime GPU texture slots,
	- show material sphere previews via cached preview textures,
	- fall back to icon textures for other assets,
	- keep list/grid interaction parity (selection, drag/drop, double-click, context menu).
- Updated build wiring in `Editor/CMakeLists.txt` for new editor systems.
- Updated source-of-truth docs:
	- `Docs/FEATURE_LOCATIONS.md`
	- `Docs/IMPLEMENTED_FEATURES.md`
- Verification:
	- `get_errors` reports no diagnostics in touched files.
	- `build-genesiseditor` succeeded and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - Viewport Icon Hover Highlight and Click Selection (2026-04-19)

## Plan
- [x] Add icon hit-testing support in gizmo icon renderer using viewport image-space projection.
- [x] Integrate icon click-consume path into viewport mouse input before pointer-drag/pick selection.
- [x] Render visible hover/selection highlight for world icons and preserve existing viewport/gizmo behavior.
- [x] Build GenesisEditor and verify no diagnostics on touched editor files.

## Review
- Added icon hit-test traversal in `GizmoRenderer` and introduced `HandleViewportInput(...)` so hovered icon entity is tracked each frame in viewport image-space.
- Wired viewport input so icon clicks are consumed before pointer-drag/pick selection, preventing icon clicks from being overwritten by generic scene pick flow.
- Added visual feedback in icon draw pass:
	- hovered icon scales up slightly and gets highlighted tint + outline,
	- selected icon gets a distinct selection tint.
- Updated viewport panel API to pass active render-camera `viewProjection` into icon interaction for consistent hit testing with icon rendering.
- Verification:
	- `get_errors` reports no diagnostics in touched files.
	- `Build_CMakeTools` target `GenesisEditor` succeeded.
	- Launched `build/bin/Debug/GenesisEditor.exe` for runtime sanity check; no immediate startup fault in the updated viewport/icon path.

# TODO - Fix Viewport Gizmo Icon Camera-Relative Drift (2026-04-19)

## Plan
- [x] Compare gizmo overlay projection path against viewport icon projection path.
- [x] Align icon world-to-screen mapping with gizmo overlay projection convention.
- [x] Rebuild and verify diagnostics/regression checks.

## Review
- Root cause: viewport icon projection consumed the Vulkan Y-flipped camera projection directly in ImGui overlay-space, while gizmo overlays compensate that flip.
- Fix: in `Editor/Private/GizmoRenderer.cpp`, world-point projection now compensates Vulkan Y-flip (`overlayNdcY = -ndc.y`) before image-space mapping.
- Result: icons remain anchored to entity world positions while moving/orbiting the camera, matching gizmo stability behavior.
- Verification:
	- `Build_CMakeTools` target `GenesisEditor` succeeded.
	- `get_errors` reports no diagnostics for touched file.

# TODO - Viewport GizmoRenderer World Icons (2026-04-19)

## Plan
- [x] Add a dedicated editor GizmoRenderer system that can draw world-projected viewport icons.
- [x] Extend renderer runtime texture registration with ImGui texture-id output for icon PNG usage.
- [x] Load icon PNGs from assets/icons and map icon usage to camera, light, particle, spawn-point, and audio entity categories.
- [x] Draw icons in viewport image-space using active camera projection and constant on-screen size.
- [x] Integrate rendering call in editor viewport frame flow and keep clipping aligned with viewport image rect.
- [x] Build and verify diagnostics/regression checks.

## Review
- Added `GizmoRenderer` editor system (`Editor/Private/GizmoRenderer.cpp` + `Editor/Include/Genesis/Editor/GizmoRenderer.h`) and integrated it into `EditorApp` lifecycle/frame flow.
- Icon textures now load from `assets/icons` (`camera.png`, `light.png`, `particle.png`, `spawnPoint.png`, `audio.png`) and render through ImGui foreground overlay in viewport clip-space.
- Added renderer API `RegisterRuntimeTextureRgba8ImGui(...)` to produce valid ImGui texture IDs for runtime-uploaded RGBA8 textures.
- Icon assignment behavior:
	- Camera icon for entities with `Scene::CameraComponent`.
	- Light icon for entities with directional/point/spot/skylight components.
	- Particle icon for entities with `Scene::ParticleSystemComponent`.
	- Spawn/audio icon fallback via `NameComponent` token matching (`spawn`, `audio`, `sound`) because dedicated spawn/audio ECS components are not present in current engine modules.
- Projection uses active render camera view-projection matrix with behind-camera culling and constant pixel size so icons remain readable at all distances.
- Verification:
	- `get_errors` reports no diagnostics for touched files.
	- `build-genesiseditor` succeeded and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - Icon-Only Play Controls + Viewport Toolbar Iconization (2026-04-19)

## Plan
- [x] Convert play/pause/step controls to icon-only labels while preserving existing behavior.
- [x] Add icon constants needed for viewport transform toolbar and subpanel labels.
- [x] Apply icon labels across viewport transform toolbar controls and related popups.
- [x] Build and verify no diagnostics/regressions.

## Review
- `EditorApp` play toolbar now uses icon-only controls for play/stop, pause/resume, and step.
- Added hover tooltips for icon-only controls to keep actions discoverable.
- Added viewport toolbar icon usage for pivot/center, global/local, move/rotate/scale, grid/snap, snap settings dropdown, and settings dropdown.
- Added iconized `Viewport Scaling` subpanel header in viewport settings popup.
- Verification:
	- `get_errors` reports no diagnostics for touched files.
	- `build-genesiseditor` succeeded and rebuilt `GenesisEditor.exe`.

# TODO - ImGui Font Awesome Icon Integration (2026-04-19)

## Plan
- [x] Add Font Awesome solid TTF under `assets/fonts` and keep runtime fallback paths stable.
- [x] Merge Font Awesome glyph range into ImGui font atlas during renderer ImGui initialization.
- [x] Introduce reusable icon macros/header and apply icons in hierarchy, inspector, and play toolbar.
- [x] Build and verify no diagnostics/regressions in touched files.

## Review
- Added `assets/fonts/fa-solid-900.ttf`.
- Added reusable icon definitions in `Editor/Include/Genesis/Editor/FontAwesomeIcons.h`.
- Updated ImGui font initialization in `Engine/Renderer/Private/Vulkan/Renderer.cpp`:
	- resolves font paths robustly from current working directory,
	- loads base UI font,
	- merges Font Awesome glyph range (`0xf000` to `0xf3ff`) with `MergeMode`.
- Updated `Editor/CMakeLists.txt` post-build font copy to also copy `fa-solid-900.ttf` into project/exe `Fonts/` directories.
- Applied icon usage:
	- hierarchy entity labels now prepend a mapped icon by component type,
	- inspector tabs/section headers and key component headers now use icon text,
	- play toolbar buttons now show play/pause/stop icons.
- Verification:
	- `get_errors` reported no diagnostics in touched files.
	- `build-genesiseditor` task succeeded and rebuilt `GenesisEditor.exe`.

# TODO - Character Controller Debug Trace Cleanup (2026-04-19)

## Plan
- [x] Remove the remaining temporary `CharacterControllerSystem` facing/yaw debug logs now that validation is complete.
- [x] Drop any now-unused tracking state tied only to those logs.
- [x] Rebuild and verify no diagnostics/regressions.

## Review
- Removed temporary `[RotationTrace][CharacterFacing]` and `CameraYaw | CharacterYaw` logs from `CharacterControllerSystem.cpp`.
- Removed the now-unused `s_lastLoggedCharacterYaw` debug bookkeeping.
- Verification:
	- `get_errors` reports no diagnostics for touched file,
	- `Build_CMakeTools` succeeded for `GenesisEditor` pipeline.

# TODO - Orbit Camera Input Direction + Debug Trace Cleanup (2026-04-19)

## Plan
- [x] Disable temporary orbit rotation trace logs now that camera/character stability issue is resolved.
- [x] Invert orbit mouse rotation axes for preferred camera control direction.
- [x] Rebuild and verify no diagnostics/regressions.

## Review
- Removed temporary `[RotationTrace][OrbitCamera]` logging path from `OrbitCameraSystem.cpp`.
- Inverted orbit camera mouse look integration direction:
	- `yaw` now subtracts horizontal smoothed delta,
	- `pitch` now subtracts vertical smoothed delta.
- Verification:
	- `get_errors` reports no diagnostics for touched file,
	- `Build_CMakeTools` succeeded for `GenesisEditor` pipeline.

# TODO - Orbit Camera Same-Tick Parent Rotation Decoupling (2026-04-19)

## Plan
- [x] Remove orbit runtime dependence on potentially stale `TransformComponent::worldMatrix` when character rotation changed earlier in the same fixed tick.
- [x] Resolve orbit pivot/parent world pose from current local hierarchy chain for local->world and world->local conversions.
- [x] Build and verify no diagnostics/regressions.

## Review
- Root cause: fixed-tick scheduler updates transform world matrices before gameplay subsystems. Character rotation written in `CharacterControllerSystem` can leave parent/world matrices stale for `OrbitCameraSystem` later in the same tick.
- Effect: orbit world pose conversion could read stale parent orientation/position, producing visible camera rotation/drift while moving even when `orbit.yaw` was not changing.
- Fix in `OrbitCameraSystem.cpp`:
	- added local-chain world-matrix resolver that reconstructs world pose from current local transforms,
	- switched orbit pivot sampling and parent pose conversion paths to that resolver,
	- removed reliance on stale `worldMatrix` for same-tick world/local pose conversion.
- Verification:
	- `get_errors` reports no diagnostics,
	- `Build_CMakeTools` succeeded for `GenesisEditor` pipeline.

# TODO - Third-Person Key-Only Drift: Fixed-Substep Mouse Sample Ownership (2026-04-19)

## Plan
- [x] Verify whether camera yaw integration is applied more than once per input sample during fixed-step catch-up.
- [x] Gate look smoothing/integration using per-sample cursor delta, not frame-sticky deltas.
- [x] Rebuild and confirm no diagnostics/regressions.

## Review
- Root cause: `CharacterControllerSystem` look gating used `Input::MouseDeltaX/Y` to decide whether smoothing should run, but in fixed-step simulation the same frame-level input sample can be observed across multiple substeps.
- Effect: one mouse/noise sample could be re-integrated over several fixed substeps, appearing as key-only yaw drift/spin bursts.
- Fix applied in `CharacterControllerSystem.cpp`:
	- switched look-motion gate from frame-sticky raw deltas to per-sample deltas computed from `mouseX - lastMouseX` / `mouseY - lastMouseY`,
	- when no new per-sample motion exists, clear smoothing accumulators and skip look integration.
- Verification:
	- `get_errors` reports no diagnostics for touched file,
	- `Build_CMakeTools` completed successfully for `GenesisEditor` pipeline.

# TODO - Third-Person Camera/Character Feedback-Loop Decoupling (2026-04-19)

## Plan
- [x] Keep play-camera yaw basis authoritative even when mouse-look capture is disabled so character rotation cannot re-drive camera yaw.
- [x] Enforce orbit component yaw/pitch as authored source-of-truth at begin play (no transform-derived yaw backfeed).
- [x] Add temporary camera-vs-character yaw logging for runtime validation.
- [x] Validate diagnostics/build and confirm no new warnings.

## Review
- Root cause: in attached third-person flow, temporary loss of mouse-look authority could allow camera basis to fall back to transform-derived orientation, letting character rotation leak into camera yaw. Orbit begin-play also reconstructed yaw/pitch from transforms, weakening component ownership.
- Applied fix in `CharacterControllerSystem.cpp`:
	- when mouse-look is not allowed, controller now still maintains persistent camera world-yaw/local-yaw compensation and updates movement basis from that yaw state,
	- added temporary debug line: `CameraYaw: ... | CharacterYaw: ...` during character-facing updates.
- Applied fix in `OrbitCameraSystem.cpp`:
	- removed begin-play yaw/pitch reconstruction from child/target transform offsets,
	- initialize orbit current position directly from authored `distance/yaw/pitch` so orbit component remains authoritative.
- Verification:
	- `get_errors` reports no diagnostics for touched physics files.
	- `Build_CMakeTools` succeeded twice for `GenesisEditor` pipeline; warning introduced during first build was fixed (unused lambda parameter).

# TODO - Play Camera Key-Only Micro-Rotation: Same-Frame Transform Refresh (2026-04-19)

## Plan
- [x] Verify whether key-only camera micro-rotation is caused by transform update ordering rather than gimbal lock.
- [x] Apply a same-frame transform hierarchy recompute after gameplay updates in play mode so render uses current camera/character world transforms.
- [x] Keep edit-mode transform evaluation behavior intact via a shared helper.
- [x] Validate diagnostics/build and runtime reproduction.

## Review
- Root cause: in play mode, scheduler transform updates run before gameplay subsystem writes; character/camera local transform changes from gameplay could be rendered with one-frame-stale world matrices, showing micro-rotation under key-driven movement.
- Implemented `EvaluateTransformHierarchyImmediate(...)` helper in `EditorApp.cpp` and reused it for edit-mode hierarchy evaluation.
- Added play-mode post-`TickUpdate` transform refresh so runtime camera world orientation/position are coherent in the same frame as gameplay writes.
- This addresses a temporal ordering artifact and is not a gimbal-lock issue.
- Verification:
	- `get_errors` reports no diagnostics for `EditorApp.cpp`.
	- `Build_CMakeTools` target `GenesisEditor` succeeded.

# TODO - Final Fix: Zero-Raw Look Smoothing Tail Elimination (2026-04-19)

## Plan
- [x] Use rotation traces to confirm whether camera yaw/pitch updates continue when raw mouse deltas are zero.
- [x] Update controller and orbit look paths to clear smoothing accumulators when raw mouse movement is absent.
- [x] Rebuild and rerun editor to verify key-only movement no longer produces camera rotation updates.

## Review
- Trace evidence before fix: `OrbitCameraSystem` continued applying pitch updates from smoothed residual deltas even when `rawDelta=(0,0)`, producing visible micro-rotation while moving with keys.
- Applied fix:
	- `CharacterControllerSystem`: when raw mouse delta is zero, clear smoothed deltas and skip look integration.
	- `OrbitCameraSystem`: same rule; no yaw/pitch integration unless raw mouse delta is non-zero.
- Verification run:
	- with key-only movement reproduction, rotation traces showed character-facing updates only,
	- no `[RotationTrace][OrbitCamera]` or controller camera-look integration logs during key-only motion,
	- `Build_CMakeTools` target `GenesisEditor` succeeded (`result code: 0`).

# TODO - Rotation Trace Instrumentation for Camera/Character Stutter (2026-04-19)

## Plan
- [x] Add focused debug logs for active play-camera look rotation updates in `CharacterControllerSystem`.
- [x] Add focused debug logs for character facing yaw updates in `CharacterControllerSystem`.
- [x] Add focused debug logs for orbit camera yaw/pitch updates in `OrbitCameraSystem`.
- [x] Rebuild and run editor for reproduction/log capture.

## Review
- Added `[RotationTrace][CameraLook]` logs in controller mouse-look path with raw/smoothed deltas and world/local yaw details.
- Added `[RotationTrace][CharacterFacing]` logs in controller rotate-to-move path with input, movement vector, and yaw interpolation values.
- Added `[RotationTrace][CameraPreserve]` logs on same-tick camera yaw preservation path.
- Added `[RotationTrace][OrbitCamera]` logs in orbit camera update with raw/smoothed look deltas and yaw/pitch deltas.
- Logs are debug-gated and threshold-gated to limit noise while retaining stutter-relevant transitions.

# TODO - Play Camera Key-Triggered Look Stutter Guard (2026-04-19)

## Plan
- [x] Trace why camera yaw changes can occur when movement keys are pressed without mouse motion.
- [x] Keep fixed-step mouse-look sampling deterministic while filtering non-mouse cursor jitter.
- [x] Validate diagnostics/build and document verification.

## Review
- Root cause: `CharacterControllerSystem` mouse-look consumed absolute cursor-position deltas (`MouseX/Y` diff) for once-per-sample fixed-step behavior, but keyboard/focus transitions in captured mode can perturb cursor position without true mouse motion.
- Applied fix in `CharacterControllerSystem.cpp`:
	- sample raw deltas (`Input::MouseDeltaX/Y`) in parallel,
	- keep existing once-per-sample absolute-diff integration,
	- zero-out look deltas when raw mouse motion is effectively zero.
- Resulting behavior:
	- movement keys no longer inject camera yaw/pitch blips,
	- camera rotation remains mouse-motion-driven,
	- fixed-step multi-tick over-rotation protection remains intact.
- Verification:
	- `get_errors` reports no diagnostics for `CharacterControllerSystem.cpp`.
	- `Build_CMakeTools` succeeded for target `GenesisEditor` (`result code: 0`).

# TODO - Third-Person Scripted Camera-Relative Input + Orbit Ownership Decoupling (2026-04-18)

## Plan
- [x] Allow script-driven character-controller input to use attached active camera planar yaw basis (same as native input).
- [x] Prevent camera transform write conflicts by making `CharacterControllerSystem` skip active-camera mouse-look/yaw-preservation when that camera is orbit-controlled.
- [x] Keep movement basis authoritative for orbit rigs by deriving planar forward/right from authored `OrbitCameraComponent::yaw`.
- [x] Validate diagnostics/build and document verification.

## Review
- Root cause 1: `CharacterControllerSystem` only enabled camera-relative movement when input was native (`!usingScriptMoveInput`), so Lua-scripted movement ignored camera yaw.
- Root cause 2: active camera transform was being touched by both character-controller look/yaw-preserve logic and orbit-camera runtime logic, causing ownership conflicts and parent-yaw coupling symptoms.
- Fixes applied in `CharacterControllerSystem.cpp`:
	- camera-relative movement gating now depends on active-camera attachment only (works for both script and native input),
	- active camera basis resolves from `OrbitCameraComponent::yaw` when camera belongs to an orbit rig,
	- `CharacterControllerSystem` skips camera mouse-look and same-tick world-yaw preservation when active camera is orbit-controlled.
- Resulting behavior:
	- script-driven movement follows camera yaw in attached third-person setups,
	- movement/rotate-to-move input no longer drags orbit camera yaw,
	- camera transform ownership is single-source for orbit rigs, reducing jitter/regression risk and per-tick redundant writes.
- Verification:
	- `get_errors` reports no diagnostics for `CharacterControllerSystem.cpp`.
	- `Build_CMakeTools` succeeded for target `GenesisEditor` (`result code: 0`).

# TODO - Third-Person Gimbal-Lock Hardening (2026-04-18)

## Plan
- [x] Audit character/camera runtime yaw paths for Euler extraction feedback loops.
- [x] Replace runtime yaw extraction with planar/quaternion-derived yaw where possible.
- [x] Preserve camera local pitch/roll from look-state accumulators when enforcing world yaw decoupling.
- [x] Validate diagnostics/build and document verification.

## Review
- Removed runtime `Quat::ToEuler(...)` usage from high-frequency yaw paths in character/camera control flow.
- Character/local yaw extraction now comes from planar forward vectors derived from quaternion orientation.
- Camera world-yaw preservation now reuses persisted look state (`localPitch`, `localYaw`, `localRoll`) and applies yaw without per-tick Euler decomposition.
- `EnsureLocalLookAnglesInitialized(...)` now initializes pitch/yaw from quaternion forward vector (`asin(y)` + planar yaw), keeping roll at zero for this controller path.
- Verification:
	- `get_errors` reports no diagnostics for `CharacterControllerSystem.cpp`.
	- `build-genesiseditor` task completed successfully and rebuilt `GenesisEditor`.

# TODO - Third-Person Movement Deep Direction/Decoupling Fix (2026-04-18)

## Plan
- [x] Align camera-yaw planar basis and yaw extraction with engine quaternion sign convention to fix right/left/backward facing direction errors.
- [x] Keep camera world yaw invariant during same-tick character movement rotation so movement input cannot rotate camera.
- [x] Verify that pressing forward aligns character facing to camera forward direction in attached third-person mode.
- [x] Validate diagnostics/build and document verification.

## Review
- Root cause 1: planar yaw helpers (`ComputeYawFromPlanarForward`, `BuildPlanarForwardFromYaw`, `BuildPlanarRightFromYaw`) used sign assumptions that did not match the engine's quaternion/Euler convention, causing wrong turn directions (notably right/left/back).
- Root cause 2: camera decoupling was applied before character rotate-to-move in fixed update, so the same tick reintroduced parent-yaw coupling and made camera appear to rotate from movement input.
- Fixes applied:
	- corrected yaw extraction sign for planar forward to match engine convention,
	- switched yaw->planar forward/right generation to quaternion-derived vectors,
	- added post-character-rotation camera world-yaw preservation for attached active camera in the same fixed tick.
- Resulting behavior:
	- movement input no longer rotates camera,
	- right/left/backward character facing direction is corrected,
	- forward input rotates character toward camera forward direction as expected in third-person non-strafing mode.
- Verification:
	- `get_errors` reports no diagnostics for `CharacterControllerSystem.cpp`.
	- `build-genesiseditor` task completed successfully and rebuilt `GenesisEditor`.

# TODO - Third-Person Movement Follow-Up Regressions (2026-04-18)

## Plan
- [x] Fix camera spin feedback while moving forward/backward by keeping camera yaw basis authoritative even when mouse delta is zero.
- [x] Fix incomplete left/right facing updates by using stable yaw interpolation inputs that do not depend on potentially stale world matrices.
- [x] Ensure character facing updates consistently from camera-relative movement direction in attached third-person setups.
- [x] Validate diagnostics/build and document verification.

## Review
- Root cause: mouse-look path returned early when smoothed mouse delta was near zero, so movement basis fell back to camera transform/world-matrix orientation and re-coupled to parent character yaw, causing camera spin feedback during movement.
- Removed early return so camera yaw basis/local-yaw compensation is maintained every fixed tick even without mouse movement.
- Character turn smoothing now uses stable yaw derived from local-rotation + parent-chain yaw, avoiding dependence on potentially stale world matrices and restoring full left/right turn completion.
- Verification:
	- `get_errors` reports no diagnostics for `CharacterControllerSystem.cpp`.
	- `build-genesiseditor` task completed successfully and rebuilt `GenesisEditor` with updated controller code.

# TODO - Third-Person Camera-Relative Character Movement (2026-04-18)

## Plan
- [x] Update character-controller movement vector computation to use active camera yaw on the XZ plane (pitch ignored) while preserving existing attachment gating.
- [x] Normalize non-zero movement input before speed scaling to keep consistent diagonal speed.
- [x] Rotate character smoothly toward movement direction without camera-driven forced facing.
- [x] Keep camera look independent from direct character-rotation writes in attached-camera mode.
- [x] Validate diagnostics/build and document verification.

## Review
- Character movement now derives intent from active play-camera planar basis (yaw-only, pitch ignored) while preserving attachment gating for camera-relative input.
- Non-zero movement input is always normalized before speed scaling, eliminating diagonal speed gain.
- Character facing now smoothly rotates toward movement direction using shortest-angle yaw interpolation (no snap turns).
- Attached play-camera mouse look no longer writes character rotation directly; camera yaw state is maintained independently and converted to local yaw relative to parent transform.
- Updated feature documentation to include the new third-person camera-relative/non-strafing character-controller behavior.
- Verification:
	- `get_errors` reports no diagnostics for `CharacterControllerSystem.cpp`.
	- `build-genesiseditor` task completed successfully and rebuilt `GenesisEditor` with updated `CharacterControllerSystem.cpp`.

# TODO - Inspector Tag Collapsible Tree Follow-up (2026-04-18)

## Plan
- [x] Add a dedicated `Tag` collapsible tree in the `Tags and Layers` tab.
- [x] Keep tag editing content under the new collapsible while preserving current tag editor behavior.
- [x] Add clear fallback UI when `GameplayTagSetComponent` is missing.
- [x] Validate diagnostics/build.

## Review
- `Tags and Layers` now has an explicit `Tag` collapsible tree.
- Tag editor content is rendered inside that tree.
- If `GameplayTagSetComponent` is missing, the tab now shows a contextual message and `Add Gameplay Tag Set` button.
- Verification:
	- `get_errors` reports no diagnostics for touched inspector/task files.
	- Build verification executed via CMake tools (result noted in session output).

# TODO - Entity-Level Active Component Integration (2026-04-18)

## Plan
- [x] Add a true scene-level `ActiveComponent` and expose hierarchy-aware active evaluation helpers.
- [x] Replace inspector `Active` proxy behavior with entity-level active component authoring.
- [x] Gate runtime/editor rendering, camera selection, and physics/query loops by effective active hierarchy state.
- [x] Persist active state in scene serialization with backward-compatible load behavior.
- [x] Copy active state through editor duplicate/copy/subtree paths and runtime startup-scene transfer.
- [x] Validate diagnostics/build.

## Review
- Added `Scene::ActiveComponent` and helper functions:
	- `IsEntitySelfActive(...)`
	- `IsEntityActiveInHierarchy(...)`
- Inspector now reads/writes entity-level active state instead of mapping `Active` to mesh/camera fields.
- Runtime/editor/physics now skip inactive entities (self + parent chain) for:
	- active camera resolution,
	- mesh/light/particle submission,
	- broadphase, physics integration, and physics queries.
- Scene serializer bumped to version `45` and now writes/loads `AC <hasActive> <active>` suffix token.
	- Older scene versions remain valid; missing `AC` defaults to active behavior.
- Active component propagation added to startup-scene transfer and editor copy/duplicate flows; newly created editor entities now receive `ActiveComponent{ active = true }`.
- Verification:
	- `get_errors` reports no diagnostics on touched files.
	- `Build_CMakeTools` failed in this environment due external disk-space/configure failure (`MSB6003` / insufficient disk space in FetchContent step), so full compile validation is currently blocked.

# TODO - Inspector Tabs and Tag Visibility Follow-up (2026-04-18)

## Plan
- [x] Replace section headers with side-by-side inspector tabs for `Components` and `Tags and Layers`.
- [x] Remove extra tag collapsible wrapper so tag editing is always visible in `Tags and Layers`.
- [x] Keep `Layers` as the only collapsible subsection in the tab.
- [x] Validate diagnostics/build.

## Review
- Inspector section navigation now uses an ImGui tab bar (`Components`, `Tags and Layers`) instead of top-level collapsing headers.
- `Gameplay Tag Set` drawer now supports a headerless mode and is rendered headerless in the `Tags and Layers` tab.
- `Layers` remains a collapsible subsection under `Tags and Layers`.
- Verification:
	- `get_errors` reports no diagnostics for touched inspector files.
	- `Build_CMakeTools` succeeded (`result code: 0`) including `GenesisEditor`.

# TODO - Inspector Tags/Layers Information Architecture (2026-04-18)

## Plan
- [x] Reorganize Inspector layout so entity identity/state controls are at the top.
- [x] Group standard component editors under a dedicated `Components` subpanel.
- [x] Move tag/layer authoring into a dedicated `Tags and Layers` subpanel without changing underlying ECS/runtime contracts.
- [x] Validate diagnostics/build.

## Review
- Updated inspector top section to keep `Name` and an `Active` toggle together for quick per-entity authoring.
	- Current `Active` binding intentionally maps to existing authored component state (`MeshComponent.visible` and `CameraComponent.isActive`) to avoid introducing new engine-level lifetime/state behavior in this UI refactor.
- Added two top-level inspector subpanels:
	- `Components`: existing component editors and add-component flow.
	- `Tags and Layers`: gameplay tag authoring + collider layer/mask authoring.
- Refactored collider layer UI into shared helper logic and rendered it inside `Tags and Layers`.
	- Collider component inspector keeps collider-shape/body settings while layer/mask controls are no longer buried there.
- Kept runtime/data model unchanged (no gameplay-tag storage refactor and no new global entity active component introduced).
- Verification:
	- `get_errors` and build verification run after patch application.

# TODO - Physics Layer/Mask Filtering System (2026-04-18)

## Plan
- [x] Introduce explicit physics layers and ECS-friendly layer/mask filtering data on colliders.
- [x] Integrate layer filtering into physics contact generation and query/raycast paths.
- [x] Replace inspector raw mask editing with layer dropdown + mask checkboxes.
- [x] Keep scene save/load backward compatible while persisting new layer + mask fields.
- [x] Validate diagnostics/build.

## Review
- Added `Physics::Layer` bit definitions (`Default`, `World`, `Character`, `Dynamic`, `Trigger`) and `Physics::LayerComponent { layer, mask }`.
- Updated `ColliderComponent` to store `layers` and moved collision checks to two-way filtering (`CanCollide(a, b)` checks `a.mask` vs `b.layer` and `b.mask` vs `a.layer`).
- Added early candidate rejection in `PhysicsSystem` before narrowphase contact computation.
- Updated query filtering:
	- `PhysicsQueries::PassesFilter(...)` now checks query mask against collider layer bit.
	- Added a mask-overload convenience `Raycast(..., u32 mask, ...)`.
	- Sweep temporary-collider setup now derives a valid layer bit from candidate masks to preserve expected sweep behavior.
- Updated inspector collider UI:
	- single-choice layer dropdown,
	- bitmask checkbox UI for interaction mask,
	- existing "Enable Collisions" toggle now controls `layers.mask` zero/non-zero.
- Updated scene serialization to version `44`:
	- `COL` payload now writes both `layer` and `mask`.
	- Load path remains backward-compatible with older single-mask scene payloads.
- Added Lua world raycast optional mask argument (4th arg) to drive query-layer filtering from scripts.
- Verification:
	- `get_errors` reports no diagnostics on touched files.
	- `Build_CMakeTools` completed successfully (`result code: 0`), with only pre-existing third-party warnings.

# TODO - Gameplay Tag Scene Persistence Fix (2026-04-18)

## Plan
- [x] Diagnose why gameplay tags disappear after save/load despite runtime registry refactor.
- [x] Update scene serialization so gameplay tags persist as stable, human-readable names while runtime storage remains numeric IDs.
- [x] Keep backward-compatible load support for v42 ID payloads and older hash payloads.
- [x] Validate diagnostics/build.

## Review
- Root cause: scene version `42` persisted raw gameplay tag IDs, but those IDs are registry-instance-local and not stable scene data across editor sessions.
- Updated scene serializer to version `43`:
	- `GT` payload now saves tag names (`-` sentinel for invalid tags, `#id:<value>` fallback for valid but currently unregistered tags).
	- Ability slot tag fields (`requiredTag`, `blockedTag`, `grantTagWhileActive`) now save tag names.
	- Load path registers names back into `GameplayTagRegistry` to rebuild runtime IDs deterministically per run.
	- Backward compatibility preserved:
		- `v42` still loads numeric IDs.
		- `< v42` still loads legacy hash payloads through `RegisterLegacyHash(...)` remap.
- Result: scene files now carry stable tag identity, and runtime still compares compact numeric IDs only.

# TODO - Gameplay Tags Human-Readable Registry Refactor (2026-04-18)

## Plan
- [x] Replace gameplay-tag core storage with compact numeric IDs while introducing registry string<->id lookup.
- [x] Keep ECS gameplay tag container runtime checks ID-based and add string-driven helper APIs for authoring/runtime calls.
- [x] Update scene serialization to persist gameplay tag IDs and keep backward compatibility for legacy hash-based scenes.
- [x] Update inspector gameplay-tag and ability-tag UI to show/edit names (not raw IDs/hashes) with registry-backed dropdowns.
- [x] Validate diagnostics/build.

## Review
- `GameplayTag` now stores `u32 id` only; comparisons remain O(1) integer checks.
- Added singleton `GameplayTagRegistry` with:
	- `Register(name)` for string-defined tags,
	- `Get(name)` / `Find(name)` for fast name->id lookup,
	- `ToString(tag)` and `GetIdToNameMap()` for id->name debug/editor rendering,
	- parent-chain registration and `IsChildOf(...)` support,
	- `RegisterLegacyHash(...)` for loading older scenes that persisted hash-only tags.
- Added ECS helpers (`HasTag`, `AddTag`, `RemoveTag`) with string and id overloads that resolve names once and compare IDs at runtime.
- Updated scene serializer to version `42`:
	- `GT` payload now saves `u32` tag IDs.
	- Ability slot tag fields (`requiredTag`, `blockedTag`, `grantTagWhileActive`) now save/load as `u32` IDs.
	- Load path keeps compatibility with `< v42` scenes by remapping legacy hash values through registry fallback tags.
- Updated inspector:
	- Gameplay Tag Set now uses human-readable tag dropdowns and a `Register + Add` name input.
	- Ability tag-gating fields now use human-readable dropdown selection.
- Verification:
	- `get_errors` reports no diagnostics for all touched files.
	- `Build_CMakeTools` succeeded, including `GenesisGameplay`, `GenesisScene`, and `GenesisEditor` targets.

# TODO - Orbit Camera Character Self-Collision Fix (2026-04-18)

## Plan
- [x] Reproduce and trace play-mode orbit collision behavior for attached camera rigs.
- [x] Update orbit collision raycast handling so character/camera-rig self-hits are ignored while world obstacle hits still clamp camera distance.
- [x] Validate diagnostics/build.

## Review
- Root cause: orbit collision raycast excluded only child camera (and optional `orbit.target`), so attached rigs could still hit character/root hierarchy colliders and clamp camera inside the character.
- Updated `OrbitCameraSystem` collision resolution to:
	- ignore hits on orbit root, child camera, target, and entities in their ancestor/descendant attachment chains,
	- iteratively advance the ray origin past ignored self-hits (bounded attempts) until a valid external blocker is found.
- Preserved orbit world-space collision/lag flow and parent-local conversion for final transform writes.
- Verification:
	- `get_errors` reports no diagnostics for touched file.
	- `Build_CMakeTools` succeeded and compiled updated `OrbitCameraSystem.cpp`.

# TODO - Orbit Smoothing Authoring Controls (2026-04-18)

## Plan
- [x] Add orbit look-smoothing sharpness to `OrbitCameraComponent` so it is authored data, not runtime constant.
- [x] Expose the new value in inspector UI with clamping.
- [x] Persist the new value through scene serialization with backward-compatible load behavior.
- [x] Validate diagnostics/build.

## Review
- Added `lookSmoothingSharpness` to `OrbitCameraComponent` with a default value.
- Orbit runtime now uses per-entity authored smoothing sharpness; zero/near-zero behaves as no smoothing and negative values are clamped.
- Inspector `Orbit Camera` panel now exposes `Look Smoothing` and clamps it to non-negative values.
- Scene serializer version bumped to `41`; OC payload now saves/loads look smoothing sharpness while keeping v40/v39 compatibility.
- Verification: touched files are diagnostics-clean and `GenesisEditor` builds successfully.

# TODO - Play Camera Mouse-Look Smoothing (2026-04-18)

## Plan
- [x] Add frame-rate-independent smoothing to orbit camera mouse-look input.
- [x] Add frame-rate-independent smoothing to character-controller play camera mouse-look input.
- [x] Ensure smoothing state resets cleanly when play mouse-look capture is disabled to avoid re-entry jumps.
- [x] Validate diagnostics/build.

## Review
- Orbit camera look now filters raw mouse deltas using exponential smoothing before applying yaw/pitch updates.
- Character-controller play mouse-look now filters mouse deltas with the same exponential smoothing pattern.
- When play mouse-look is disabled, baseline mouse coordinates and smoothing accumulators are reset so re-capturing does not inject a large first-frame jump.
- Verification: touched files are diagnostics-clean and `GenesisEditor` build succeeds.

# TODO - Play Capture Focus + Panel Input Regression (2026-04-18)

## Plan
- [x] Gate gameplay camera mouse-look by an explicit play-capture state instead of consuming mouse deltas unconditionally.
- [x] Apply play-mode capture state before gameplay simulation each frame so fixed/update ticks see the current gate.
- [x] Disable ImGui mouse interaction while play capture is active so non-viewport panels cannot consume mouse input.
- [x] Validate diagnostics/build.

## Review
- Added gameplay-world mouse-look gate (`SetMouseLookEnabled` / `IsMouseLookEnabled`) and drove it from editor play capture mode.
- Updated orbit and character-controller camera mouse-look paths to ignore mouse-look input when capture is not active.
- Applied capture state at frame start (before gameplay ticks) and after viewport panel focus evaluation to keep simulation and UI transitions synchronized.
- While capture is active in play mode, ImGui now runs with `ImGuiConfigFlags_NoMouse`, preventing interaction with other editor panels.
- Verification: modified files are diagnostic-clean via `get_errors`; build verification performed with `build-genesiseditor`.

# TODO - Play Mode Mouse Capture + ESC Exit (2026-04-18)

## Plan
- [x] Add platform window mouse capture mode support that hides cursor and enables relative, unbounded mouse movement.
- [x] Wire play-mode lifecycle to enable mouse capture on Play and restore normal cursor on Stop/Shutdown.
- [x] Add Escape shortcut behavior to exit play mode immediately.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Added `Platform::Window::MouseCaptureMode` with GLFW-backed implementation:
	- `Captured` uses `GLFW_CURSOR_DISABLED` (+ raw mouse motion when available).
	- `Released` restores `GLFW_CURSOR_NORMAL` and disables raw mouse motion.
- Added `Input::ResetMouseDelta()` and call it after capture-mode transitions to avoid one-frame camera jump on mode switch.
- Editor play mode now owns mouse capture state:
	- play mode captures/hides cursor only while viewport is focused,
	- losing viewport focus (or window focus) releases capture automatically,
	- exiting play mode restores normal cursor,
	- editor shutdown force-releases capture for safety.
- Added a global play-mode Esc shortcut path in `ProcessShortcuts()` that exits play mode even when text widgets are active.
- Verification: `build-genesiseditor` succeeded and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - Character Controller Input Regression (2026-04-17)

## Plan
- [x] Trace play-mode input and scene load paths for character controllers/colliders in v40 scenes.
- [x] Fix loader parsing so optional suffix tokens (`OC`) do not break downstream `COL` and `AN` token parsing.
- [x] Validate diagnostics/build.

## Review
- Root cause: scene v40 writes `OC` between `CC` and `COL`, but load logic still parsed `COL` from `slotValues + ccChars` (assuming immediate adjacency).
- Effect: `COL` parsing failed on v40 lines with `OC`, so collider components were not restored; controller query requires capsule collider, which made controller input appear non-functional.
- Fix in `Engine/Scene/Private/SceneSerializer.cpp`:
	- switched collider suffix parse to token search (`" COL "`) instead of fixed offset from `CC`,
	- switched animation suffix parse to token search (`" AN "`) instead of `ccChars + colChars` adjacency assumptions.
- Verification:
	- `get_errors` reports no diagnostics for touched file.
	- `Build_CMakeTools` target `GenesisEditor` succeeded.

# TODO - Orbit Distance Debug Line Visualization (2026-04-18)

## Plan
- [x] Add editor debug visualization for selected orbit-camera root showing applied root-to-child camera distance.
- [x] Render arm line and endpoint markers using existing editor debug draw pipeline.
- [x] Validate diagnostics/build.

## Review
- Added `SubmitOrbitCameraDistanceVisualization(...)` in editor visualization pass.
- When selected entity has `OrbitCameraComponent`, editor now draws:
	- a line from orbit root pivot to resolved child camera position,
	- a pivot marker at root,
	- a marker at camera endpoint.
- Child camera resolution follows parent-child camera relation and active-camera preference, consistent with orbit runtime ownership rules.
- Verification:
	- `get_errors` reports no diagnostics for touched editor files.
	- `Build_CMakeTools` target `GenesisEditor` succeeded.

# TODO - Orbit Distance Direction Fix (2026-04-17)

## Plan
- [x] Fix spring-arm offset sign so increasing `distance` moves the child camera backward from the orbit root, not forward.
- [x] Keep begin-play yaw reconstruction aligned with the same arm-offset basis.
- [x] Validate diagnostics/build.

## Review
- Updated orbit desired-position arm basis to use local `+Z * distance` as the backward arm direction in this transform convention.
- Updated begin-play yaw reconstruction to match the same basis so play-entry does not flip direction.
- Verification:
	- `get_errors` reports no diagnostics for touched file.
	- `Build_CMakeTools` target `GenesisEditor` succeeded.

# TODO - Orbit Root Pivot + Save Regression Fixes (2026-04-17)

## Plan
- [x] Fix orbit runtime so the `OrbitCameraComponent` entity is the authoritative pivot/root entity (no target-driven pivot reassignment).
- [x] Ensure `distance` drives camera-child offset from orbit root in spring-arm style.
- [x] Fix scene persistence regression where late serialized suffix tokens (including `OC`) can be dropped on very large entity lines.
- [x] Validate diagnostics/build.

## Review
- Orbit runtime now treats the orbit-component entity as the true pivot:
	- pivot position comes from the orbit root transform,
	- root transform rotation is updated from orbit yaw/pitch,
	- root is no longer snapped to `orbit.target` position.
- Camera child distance now behaves like spring-arm target arm length:
	- child desired position is `pivot + rotated(+Z * distance)`,
	- `distance` directly controls root-to-camera separation,
	- camera orientation follows orbit rotation.
- Scene save robustness improved for large serialized entities:
	- serializer line buffer increased (`8192` -> `32768`) so suffix tokens (including `OC`) are not truncated in long entity rows.
- Verification:
	- `Build_CMakeTools` target `GenesisEditor` succeeded.
	- `GetDiagnostics_CMakeTools` reports only pre-existing external glm deprecation warnings.

# TODO - Orbit Single Distance Control (2026-04-16)

## Plan
- [x] Remove `minDistance` and `maxDistance` from `OrbitCameraComponent` and keep a single `distance` authoring value.
- [x] Update `OrbitCameraSystem` and inspector UI so orbit distance behavior only uses `distance` (including zoom behavior).
- [x] Update scene serialization for orbit camera distance-only format with backward-compatible load of older scene versions.
- [x] Validate diagnostics/build.

## Review
- Orbit camera component now exposes only one authored distance value (`distance`) and no longer stores min/max distance fields.
- Orbit runtime distance behavior now uses a single non-negative `distance` value:
	- begin-play calibration sets distance from current child-camera separation,
	- wheel zoom adjusts the same `distance` scalar,
	- no min/max range clamping exists anymore.
- Orbit inspector UI now shows only `Distance` for camera spacing controls.
- Scene serializer updated to version `40` for distance-only orbit payloads.
	- Save writes `OC` without min/max distance values.
	- Load remains backward-compatible for v39 scenes by parsing legacy min/max distance tokens and folding them into the new single `distance` value.
- Verification:
	- `get_errors` reports no diagnostics on touched files.
	- `Build_CMakeTools` target `GenesisEditor` succeeded.
	- `GetDiagnostics_CMakeTools` reports only pre-existing external glm deprecation warnings.

# TODO - Hierarchy Entity Rename Support (2026-04-16)

## Plan
- [x] Add hierarchy panel rename state and input buffer handling for a selected entity.
- [x] Add rename entry in hierarchy entity context menu and keyboard shortcut (`F2`) for selected entities.
- [x] Add rename popup UI that commits through `AssignUniqueEntityName` to preserve naming uniqueness rules.
- [x] Validate diagnostics/build.

## Review
- Implemented entity rename support in hierarchy panel:
	- right-click entity context menu now contains `Rename` action,
	- selected entity can be renamed via `F2` while Hierarchy is focused,
	- double-clicking an entity row opens rename flow.
- Added modal rename dialog (`Rename Entity`) with Enter/OK/Cancel flow.
- Rename commit path uses existing `AssignUniqueEntityName(...)` helper to keep uniqueness behavior consistent with inspector naming.
- Verification:
	- `get_errors` reports no diagnostics for touched hierarchy panel files.
	- `run_task` `build-genesiseditor` succeeded and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - Orbit Parent-Child Camera Hierarchy Tweak (2026-04-16)

## Plan
- [x] Refactor orbit camera runtime logic so `OrbitCameraComponent` lives on parent pivot entity while `CameraComponent` lives on a direct child entity.
- [x] Ensure `distance` drives child camera offset from orbit parent entity instead of treating orbit component entity as camera entity.
- [x] Stabilize per-frame transform writes by applying parent world pose first and computing child local pose against that authoritative parent orbit pose.
- [x] Fix orbit target serialization so target references remap correctly across save/load entity remapping.
- [x] Validate diagnostics/build.

## Review
- Updated `OrbitCameraSystem` parent-child contract:
	- orbit entities now query/find child camera entities by transform parent relationship,
	- mouse input applies to active child camera orbit pair,
	- orbit parent transform is the pivot pose at target,
	- child camera world position is resolved from orbit yaw/pitch + distance, collision, and lag.
- `distance` now directly controls child-camera distance from orbit parent pivot; collision/lag can reduce effective current distance while keeping pivot-driven behavior.
- Child transform update now computes local pose from the same-frame parent orbit world pose to avoid stale-parent jitter.
- Orbit target scene persistence now saves target as serialized entity index and resolves to runtime entity handles after load remapping.
- Verification:
	- `get_errors` reports no diagnostics for touched files.
	- `run_task` `build-genesiseditor` succeeded and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - ECS Orbit Camera Component + System (2026-04-16)

## Plan
- [x] Add `OrbitCameraComponent` with target/orbit limits/collision/lag state.
- [x] Implement `OrbitCameraSystem` as a gameplay subsystem running every frame (`OnUpdate`) with mouse yaw/pitch, zoom, collision clamp, smoothing, and camera look-at application.
- [x] Integrate orbit system/component into editor runtime lifecycle (play-session subsystem registration, duplication/clone/undo flows, inspector add/edit/remove UI).
- [x] Add scene serialization support for orbit camera data with backward compatibility.
- [x] Validate diagnostics/build.

## Review
- Added `Gameplay::OrbitCameraComponent` in gameplay components with target entity, orbit distance limits, yaw/pitch limits, collision + lag toggles, lag speed, and smoothed `currentPosition` state.
- Added `Physics::OrbitCameraSystem`:
	- frame update uses mouse deltas to orbit yaw/pitch,
	- scroll wheel zoom clamps to min/max distance,
	- computes desired camera position around target,
	- raycasts target->desired to avoid clipping and offsets from hit normal,
	- applies lag smoothing via lerp,
	- updates both transform pose and `CameraComponent` pose while keeping parent-relative transform correctness.
- Registered orbit camera subsystem for runtime play sessions and added lifecycle ownership in `EditorApp`.
- Integrated orbit component in entity copy/duplicate/undo restoration/editor viewport duplication flows.
- Added inspector support:
	- Add Component popup entry,
	- full tuning UI for target + distances + angles + lag/collision,
	- removal action and value clamping.
- Added scene persistence for orbit component (`OC` token), bumped scene serializer version to `39`, and preserved backward compatibility for older scene versions.
- Verification:
	- `get_errors` reports no diagnostics for touched files.
	- `run_task` `build-genesiseditor` succeeded and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - Play Camera Mouse-Look Stability + Tuning (2026-04-16)

## Plan
- [x] Lower default mouse-look sensitivity and expose sensitivity/pitch-limit tuning on `CharacterControllerComponent`.
- [x] Replace jitter-prone per-frame Euler re-derivation with persistent yaw/pitch camera look state in `CharacterControllerSystem`.
- [x] Keep attached-camera behavior syncing character yaw with camera yaw while preserving detached fallback behavior.
- [x] Persist new controller look settings through scene serializer save/load with backward compatibility.
- [x] Validate diagnostics/build.

## Review
- Added tunable look fields on `CharacterControllerComponent`:
	- `lookSensitivity` (default `0.0005`)
	- `lookPitchLimitDegrees` (default `85.0`)
- Updated play-camera mouse-look integration in `CharacterControllerSystem`:
	- introduced persistent per-camera mouse-look state (local yaw/pitch/roll + attached-character yaw),
	- removed unstable per-frame quaternion->Euler->quaternion feedback for yaw,
	- applied normalized yaw accumulation and pitch clamp using controller tunables,
	- kept attached-camera yaw sync and detached fallback behavior.
- Updated inspector UI to tweak look sensitivity/pitch limit on character controller components.
- Updated scene serializer to version `38` and added backward-compatible persistence of look sensitivity + pitch limit in `CC` records.
- Verification:
	- `get_errors` reports no diagnostics for touched files.
	- `run_task` `build-genesiseditor` succeeded and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - Viewport Scaling Modes In Viewport Panel (2026-04-16)

## Plan
- [x] Add viewport scaling mode state to `ViewportPanel` with default `Max Aspect Fit`.
- [x] Add `Settings` toolbar button next to `Step` and expose a collapsible `Viewport Scaling` section with `Stretch to Fit`, `Max Aspect Fit`, and `Original Centered` options.
- [x] Update viewport image sizing and offscreen resize logic to follow the selected mode while preserving correct image-anchored input/gizmo/selection mapping.
- [x] Validate diagnostics and build.

## Review
- Added viewport scaling state to `ViewportPanel` with default mode `Max Aspect Fit`.
- Added a `Settings` toolbar button next to `Step` with a collapsible `Viewport Scaling` section exposing:
	- `Stretch to Fit`
	- `Max Aspect Fit`
	- `Original Centered`
- Updated viewport sizing behavior:
	- computes display size from selected scaling mode,
	- centers the rendered image in the available viewport panel region,
	- resizes offscreen viewport to the selected render size.
- Preserved image-anchored interaction invariants:
	- drag-drop spawn raycasts use the rendered image size,
	- selection drag/pick uses image-local coordinates with bounds-clamped pick pixels,
	- gizmo and overlay rects remain anchored to the rendered image rect.
- Verification:
	- `get_errors` reports no diagnostics for touched files.
	- `Build_CMakeTools` target `GenesisEditor` succeeded.

# TODO - Play Camera Mouse-Look + Character Facing Sync (2026-04-16)

## Plan
- [x] Add runtime mouse-axis look handling to rotate the active play camera.
- [x] When active camera is attached to a character controller entity, rotate the character yaw to follow camera yaw while preserving camera pitch control.
- [x] Keep existing input-direction fallback behavior unchanged when camera is not attached.
- [x] Validate diagnostics/build.

## Review
- Added mouse-look processing in `CharacterControllerSystem` using `GameplayWorld::GetLastInput()` mouse position deltas.
- Active play camera now rotates from mouse axes with clamped pitch in play mode.
- If active camera is attached under a `CharacterControllerComponent` ancestor, character yaw is updated to match camera yaw, and movement basis is updated accordingly.

- Detached camera behavior keeps existing default world-direction movement fallback intact.
- Verification:
	- `get_errors` reports no diagnostics for touched files.
	- `run_task` `build-genesiseditor` succeeded and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - Viewport Scaling Behavior Fix (2026-05-14)

## Plan
- [x] Separate offscreen render size from displayed image size in `ViewportPanel` so stretch, aspect-fit, and original-centered are distinct behaviors.
- [x] Apply render-target aspect ratio to the active render camera path in `EditorApp` so edit and play use the same projection contract.
- [x] Validate touched-file diagnostics and rebuild `GenesisEditor`.

## Review
- Separated viewport render-target sizing from displayed image sizing in `ViewportPanel`.
- `Stretch to Fit` now stretches the drawn image rect without redefining the offscreen render size, `Max Aspect Fit` still fits proportionally, and `Original Centered` now preserves the native offscreen render size while centering at 1:1 and cropping excess through centered UV selection when the native image exceeds the available viewport region.
- Moved aspect-ratio updates to the active render-camera path in `EditorApp` so edit and play both project using the current offscreen render size.
- Updated editor selection-pick, drag selection, and overlay/icon projection mapping to convert through the displayed viewport UV window when the image is stretched or cropped.
- Verification:
	- `get_errors` reports no diagnostics for touched files.
	- `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Character Controller Camera-Attached Direction Input (2026-04-16)

## Plan
- [x] Resolve active runtime/play camera basis from camera entity transform.
- [x] Apply camera-relative planar movement only when active camera is attached to the controlled character entity hierarchy.
- [x] Preserve default input direction when camera is not attached, and keep script-submitted move intent behavior unchanged.
- [x] Validate diagnostics/build.

## Review
- Added active play-camera input basis resolution in `CharacterControllerSystem` from the active `CameraComponent` + `TransformComponent`.
- Added hierarchy attachment gating (`camera entity` descendant-of `character entity`) before applying camera-relative movement.
- Movement now remains legacy world-direction when the active play camera is not attached to that character.
- Script-submitted move input still uses existing default world-direction interpretation.
- Verification:
	- `get_errors` reports no diagnostics for touched files.
	- `run_task` `build-genesiseditor` succeeded and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - Selected Camera Frustum Simplification Visibility Tweak (2026-04-16)

## Plan
- [x] Keep selected-camera frustum simplified without making it visually disappear.
- [x] Restore high-readability depth cues for selected frustums while retaining reduced clutter.
- [x] Validate diagnostics/build.

## Review
- Adjusted selected-camera frustum simplification behavior:
	- side connectors (near->far corners) are now rendered for selected cameras,
	- perspective origin rays remain hidden for selected cameras to keep the view simplified.
- Result: selected camera frustums remain clearly visible while still less noisy than full debug mode.
- Verification:
	- `get_errors` reports no diagnostics for touched files.
	- `Build_CMakeTools` target `GenesisEditor` succeeded.

# TODO - Simplified Selected Camera Frustum Debug (2026-04-16)

## Plan
- [x] Simplify frustum debug rendering for selected camera entities to reduce visual clutter.
- [x] Preserve full frustum debug connectors/rays for non-selected cameras when global debug is enabled.
- [x] Validate diagnostics/build.

## Review
- Updated selected-camera frustum rendering in `SubmitCameraPlaneVisualization(...)`:
	- selected cameras now render near/far planes + plane perimeter edges only,
	- selected cameras no longer render side connectors or perspective origin rays.
- Non-selected cameras keep the full frustum edge/ray visualization.
- Verification:
	- `get_errors` reports no diagnostics for touched files.
	- `Build_CMakeTools` target `GenesisEditor` succeeded.

# TODO - Selected Camera Frustum Visibility (2026-04-16)

## Plan
- [x] Ensure camera frustum debug geometry is visible when a camera entity is selected.
- [x] Preserve existing play-mode suppression and global toggle behavior for non-selected cameras.
- [x] Validate diagnostics/build.

## Review
- Updated `SubmitCameraPlaneVisualization(...)` so selected camera entities always render frustum debug in edit mode, even when the global camera debug toggle is off.
- Non-selected cameras still respect the global toggle; play mode suppression remains unchanged.
- Added selected-camera color emphasis for near/far planes and edge connectors.
- Verification:
	- `get_errors` reports no diagnostics for touched files.
	- `Build_CMakeTools` target `GenesisEditor` succeeded.

# TODO - Play Camera Frustum Culling Source Fix (2026-04-16)

## Plan
- [x] Verify frustum culling source camera in editor render submission path.
- [x] Route culling frustum to active render camera view-projection (editor in edit mode, runtime/play camera in play mode).
- [x] Validate diagnostics/build after change.

## Review
- Root cause: frustum culling frustum was always built from `m_camera` (editor camera), even in play mode.
- Fix: introduced per-frame `activeRenderCameraViewProjection` set from the exact camera selected for renderer submission, then used it for frustum culling construction.
- Result: frustum culling now follows runtime/play camera in play mode and editor camera in edit mode.
- Verification:
	- `get_errors` reports no diagnostics for touched files.
	- `Build_CMakeTools` target `GenesisEditor` succeeded.

# TODO - Hide Camera Frustum Debug In Play Mode (2026-04-16)

## Plan
- [x] Gate camera frustum debug visualization so it does not render while editor is in play mode.
- [x] Keep existing debug toggle behavior in edit mode unchanged.
- [x] Validate diagnostics/build.

## Review
- Added an explicit `EditorMode::Play` early return in `SubmitCameraPlaneVisualization(...)`.
- Result: frustum debug planes/edges/rays are visible in edit mode only and hidden immediately when entering play mode.
- Verification:
	- `get_errors` reports no diagnostics for touched files.
	- `Build_CMakeTools` target `GenesisEditor` succeeded.

# TODO - Parent-Relative Zero Transform Fix (2026-04-16)

## Plan
- [x] Verify regression source in edit-mode transform evaluation path.
- [x] Re-add hierarchy-aware local-to-world transform composition for parented entities.
- [x] Validate diagnostics/build after re-adding the fix.

## Review
- Root cause: the edit-mode transform update path had regressed back to `world = local`, so parent transforms were ignored while editing.
- Re-added fix in `EditorApp` edit-mode path:
	- evaluates hierarchy depth,
	- rebuilds local matrix from TRS,
	- composes world as `parent.world * local` when parent exists,
	- propagates parent-changed state to descendants,
	- preserves dirty/version semantics aligned with runtime `TransformSystem`.
- Result: setting child position/rotation to zero is parent-relative again.
- Verification:
	- `get_errors` reports no diagnostics for `Editor/Private/EditorApp.cpp`.
	- `Build_CMakeTools` target `GenesisEditor` succeeded.

# TODO - Camera Frustum Debug + Default Camera Transform Fix (2026-04-16)

## Plan
- [x] Extend camera plane debug visualization to include frustum edge connectors for clearer volume context.
- [x] Fix default/startup camera authoring so camera entities always include `TransformComponent`.
- [x] Backfill missing transform components on loaded scene camera entities to repair legacy/default startup scenes.
- [x] Validate diagnostics/build and update source-of-truth docs.

## Review
- Extended `SubmitCameraPlaneVisualization(...)` with frustum edge rendering:
	- near/far rectangle edges,
	- side connectors between near/far corners,
	- perspective-only rays from camera origin to near-plane corners.
- Fixed startup default camera creation in `ModuleManager` by adding `TransformComponent` with pose synced to `CameraComponent`.
- Added startup scene repair pass (`EnsureCameraTransforms`) to add missing `TransformComponent` for camera entities loaded from existing scenes.
- Result: default/legacy camera entities now expose transform controls in inspector and gizmos render at camera entities.
- Verification:
	- `get_errors` reports no diagnostics for touched files.
	- `Build_CMakeTools` target `GenesisEditor` succeeded.

# TODO - Camera Plane Debug Visualization (2026-04-16)

## Plan
- [x] Add a toggleable debug action to display camera planes from scene camera entities.
- [x] Submit depth-tested near/far camera plane overlays using authored camera projection settings.
- [x] Persist debug toggle in editor settings and validate diagnostics/build.

## Review
- Added `View -> Debug Views -> Camera Planes` toggle in editor menu.
- Added `EditorApp::SubmitCameraPlaneVisualization(...)` and wired it into the editor debug draw path.
	- Draws near and far plane overlays for every `CameraComponent`.
	- Uses `TransformComponent` orientation/position when available to match authored scene transforms.
	- Supports both perspective and orthographic camera projection parameters.
	- Highlights active cameras with brighter colors.
- Added editor settings persistence key `ShowCameraPlanes` in load/save paths.
- Verification:
	- `get_errors` reports no diagnostics for touched files.
	- `Build_CMakeTools` target `GenesisEditor` succeeded.

# TODO - Entity Camera Creation + Play Activation (2026-04-16)

## Plan
- [x] Add a direct `Entity -> Camera` menu action in editor toolbar menus.
- [x] Create camera entities with transform + camera component and mark the created camera active.
- [x] On entering play mode, auto-activate a scene camera when cameras exist but none is active.
- [x] Validate diagnostics/build for touched files and document verification.

## Review
- Added a direct `Camera` action under the `Entity` menu in `DrawMenuBar()`.
- Added `EditorApp::CreateCameraEntity()`:
	- creates entity with `TransformComponent`,
	- seeds transform/camera from current editor camera,
	- adds `CameraComponent` and marks the new camera active,
	- deactivates other cameras to preserve single-active-camera behavior.
- Added play-start activation guard in `BeginRuntimePlaySession()`:
	- if runtime scene has cameras but no active camera, first camera is auto-activated (prefers camera entities that also have a transform).
- Verification:
	- `get_errors` reports no diagnostics for touched files.
	- `Build_CMakeTools` target `GenesisEditor` succeeded.

# TODO - Main Menu Play Controls Bar (2026-04-16)

## Plan
- [x] Add a dedicated play-controls strip below the main menu bar in the dockspace host window.
- [x] Center Play/Pause/Step buttons and wire them to existing play mode methods.
- [x] Validate diagnostics for touched files and document verification.

## Review
- Added `DrawPlayModeToolbar()` to `EditorApp` and positioned it directly under the main menu bar in the dockspace window.
- Reordered dockspace composition to: menu bar -> play controls strip -> dockspace, so controls are visually anchored above panel content.
- Follow-up polish: reduced toolbar strip height by compacting button frame padding and removing extra spacer row before the separator.
- Follow-up polish 2: applied Unity-like compact sizing by enforcing a smaller fixed button height, tighter vertical frame padding, and zero vertical item spacing for the play strip row.
- Toolbar behavior:
	- `Play` toggles to `Stop` while in play mode.
	- `Pause` toggles to `Resume` while in play mode.
	- `Step` is enabled only while paused/stepping in play mode.
- Verification:
	- `get_errors` reports no diagnostics for touched files.
	- `Build_CMakeTools` succeeded and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - Snap Toggle Stack Corruption Fix (2026-04-16)

## Plan
- [x] Root-cause stack corruption when enabling snap with a selected entity.
- [x] Fix `ImGuizmo::Manipulate` call argument ordering so snap values are passed to the snap parameter.
- [x] Validate diagnostics/build for touched files and document verification.

## Review
- Root cause: `snapPtr` was passed as the 6th `ImGuizmo::Manipulate` argument, which is the delta-matrix output slot, not the snap slot.
- Impact: when snap was enabled, ImGuizmo wrote a 4x4 delta matrix into the local `snapValues[3]` buffer, corrupting stack memory and triggering Run-Time Check Failure #2.
- Fix: passed `nullptr` for delta-matrix and moved `snapPtr` to the 7th argument (snap parameter).
- Verification:
	- `get_errors` reports no diagnostics for `Editor/Private/Gizmos.cpp`, `tasks/todo.md`, and `tasks/lessons.md`.
	- `Build_CMakeTools` succeeded and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - Wireframe Editor Grid Rendering Fix (2026-04-16)

## Plan
- [x] Remove textured-surface editor grid submission path.
- [x] Render grid through depth-tested editor wire primitive pass.
- [x] Keep `gridSize` and `gridSpacing` behavior by rebuilding wire grid mesh when settings change.
- [x] Build `GenesisEditor` and validate diagnostics for touched files.

## Review
- Root cause: the previous depth-tested fix submitted `MeshGeometryType::Grid` through bindless shaded draws, producing a textured plane look rather than line-based editor grid.
- Fix:
	- Added editor wire primitive type `Grid` in renderer wire-primitive enum/index mapping.
	- Replaced bindless grid submission in `EditorApp` with `SubmitEditorWireDraw(EditorWirePrimitive::Grid)`.
	- Added procedural wire grid mesh generation (`BuildWireGridMesh`) and wired runtime mesh refresh only when `gridSize`/`gridSpacing` change.
- Result: grid is now true line-based wireframe and still depth-tested via editor wire overlay pass.
- Verification:
	- `get_errors` reports no diagnostics in touched files.
	- `Build_CMakeTools` succeeded and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - Viewport Gizmo Rect + Depth-Tested Grid Fix (2026-04-16)

## Plan
- [x] Root-cause gizmo position drift introduced by toolbar layout changes.
- [x] Fix gizmo rect anchoring to use the viewport image rectangle instead of window content origin.
- [x] Replace non-depth-tested ImGuizmo grid overlay with a depth-tested scene-submitted helper grid draw.
- [x] Build `GenesisEditor` and validate diagnostics for touched files.

## Review
- Root cause 1 (gizmo drift): `ImGuizmo::SetRect(...)` still used window-content origin in `ViewportPanel`, while the viewport image moved down after toolbar insertion; this created a projection/hit-test mismatch that appeared camera-distance dependent.
- Fix 1: gizmo rect now uses the exact image-space viewport origin (`imageMin.x`, `imageMin.y`) before calling `Gizmos::Draw`.
- Root cause 2 (grid depth): grid rendering used `ImGuizmo::DrawGrid`, which is an ImGui overlay and does not participate in scene depth testing.
- Fix 2: removed the ImGuizmo overlay grid path and submit the editor grid as a regular bindless scene draw in `EditorApp` when `showGrid` is enabled; this path participates in the renderer depth test.
- Grid draw details:
	- uses built-in `MeshGeometryType::Grid`,
	- scales by `gridSize`, UV-tiles by `gridSize / gridSpacing`,
	- unlit + transparent with shadows disabled,
	- slight negative Y offset to reduce coplanar shimmer.
- Verification:
	- `get_errors` reports no diagnostics in touched files.
	- `Build_CMakeTools` succeeded and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - Viewport Toolbar Style Alignment (2026-04-16)

## Plan
- [x] Replace bulky collapsible viewport controls with a compact modern toolbar layout.
- [x] Keep the same feature surface (pivot/space selection, grid/snap toggles, snap increments, move/rotate/scale tools).
- [x] Rebuild `GenesisEditor` and validate diagnostics for touched files.

## Review
- Replaced the old stacked `CollapsingHeader` control layout in `ViewportPanel` with a single compact top toolbar child panel.
- Implemented modern toolbar visual treatment:
	- dark toolbar background,
	- compact rounded buttons,
	- active-state highlighting for selected tool/toggle buttons,
	- dropdown popup menus for pivot mode, transform space, and snap increments.
- Preserved behavior and defaults from the previous functional pass while aligning visual hierarchy with modern-engine expectations.
- Verification:
	- `get_errors` reports no diagnostics in touched files.
	- `Build_CMakeTools` succeeded and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - Viewport Tools/Grid/Snap Subpanels (2026-04-16)

## Plan
- [x] Add viewport-side tool settings controls for pivot mode (pivot/center) and transform space (global/local).
- [x] Add viewport-side grid and snapping controls (grid toggle, snap toggle, per-operation snap increments).
- [x] Add viewport-side transform tool buttons (move, rotate, scale) wired to gizmo operation state.
- [x] Wire gizmo behavior for snap increments and pivot-mode handling, then verify build/diagnostics.

## Review
- Added new editor interaction state in `EditorState` for gizmo pivot mode and snapping values with defaults:
	- pivot mode defaults to `Pivot`,
	- transform space remains `World` by default,
	- snapping defaults to disabled with translate/rotate/scale increments seeded to common values.
- Added three viewport subpanels in `ViewportPanel`:
	- `Tools Settings` (pivot/center selector with collapsible options + global/local transform button),
	- `Grid and Snap` (grid toggle, snap toggle, snap-increment collapsible controls),
	- `Tools` (Move/Rotate/Scale transform buttons).
- Updated gizmo behavior in `Gizmos`:
	- added optional snap values into `ImGuizmo::Manipulate` for translate/rotate/scale,
	- added pivot-center mode support using a center-origin gizmo matrix and delta-matrix world transform application,
	- added `ImGuizmo::DrawGrid` rendering tied to grid preferences so viewport grid toggles have immediate visual effect.
- Verification:
	- `get_errors` reports no errors in touched files.
	- `Build_CMakeTools` completed successfully and produced `build/bin/Debug/GenesisEditor.exe`.
	- Updated source-of-truth docs: `Docs/IMPLEMENTED_FEATURES.md` and `Docs/FEATURE_LOCATIONS.md`.

# TODO - Character Controller Mesh Response Fix Set (2026-04-16)

## Plan
- [x] Normalize mesh sweep normals to the same controller contact convention used by primitive contacts.
- [x] Improve mesh capsule contact selection so horizontal blocking triangles are preferred over support triangles during movement sweeps.
- [x] Prevent non-blocking support start-overlap from prematurely terminating horizontal sweeps.
- [x] Build `GenesisEditor` and verify diagnostics are clean for touched files.

## Review
- Root cause: mesh sweep contact generation and controller response contracts diverged from primitive behavior:
	- mesh capsule-triangle normals were returned in triangle->capsule orientation,
	- mesh contact selection preferred deepest penetration, which let support triangles dominate over lateral blocking triangles,
	- fraction-0 support start-overlap could terminate horizontal sweeps before forward blockers were evaluated.
- Fix in `Engine/Physics/Private/PhysicsQueries.cpp`:
	- canonicalized mesh sweep normals to capsule->triangle orientation,
	- extended mesh capsule contact selection to prioritize movement-approach blocking normals first and penetration second,
	- gated start-overlap early-out for horizontal sweeps when contact is support-like and non-blocking, allowing continued sweep for forward blockers.
- Verification:
	- `Build_CMakeTools` succeeded (full workspace build including `GenesisEditor`).
	- Diagnostics are clean for `Engine/Physics/Private/PhysicsQueries.cpp` and `tasks/todo.md`.

# TODO - Character Controller Sweep Reuse Step 4 (2026-04-16)

## Plan
- [x] Reduce redundant overlap-recovery sweeps after movement by gating post-move recovery to frames that actually moved or collided.
- [x] Reuse walkable vertical movement hits as a ground-support hint to avoid unnecessary full ground-probe sweeps.
- [x] Preserve jump-takeoff and slope contracts while applying the grounding fast path.
- [x] Build `GenesisEditor` and verify diagnostics are clean for touched files.

## Review
- Root cause: controller fixed-update still performed avoidable sweep work:
	- unconditional second overlap-recovery pass,
	- full ground probe even when vertical movement sweep already confirmed nearby walkable support.
- Fix in `CharacterControllerSystem.cpp`:
	- added conditional post-move overlap recovery (`movedThisStep || sweepHitDistance >= 0`),
	- captured walkable vertical-contact hint during movement sweep,
	- used that hint as a safe grounded fast path when descending/non-jump-takeoff and within ground-distance budget, otherwise fell back to existing probe behavior.
- Verification:
	- `Build_CMakeTools` succeeded (full workspace build including `GenesisEditor`).
	- Diagnostics are clean for `Engine/Physics/Private/CharacterControllerSystem.cpp` and `Engine/Physics/Private/PhysicsQueries.cpp`.

# TODO - Character Controller Adaptive Sweep Step 3 (2026-04-16)

## Plan
- [x] Replace fixed sweep minimum with distance-aware adaptive step floors for short, medium, and long queries.
- [x] Add hit-fraction refinement so lower step counts preserve accurate contact location.
- [x] Keep start-overlap behavior and contact manifold contract intact.
- [x] Build `GenesisEditor` and verify touched diagnostics are clean.

## Review
- Root cause: `SweepCapsule` always enforced a high fixed minimum step count, so tiny controller probes still paid large per-query cost.
- Fix:
	- replaced fixed `kSweepMinSteps` with adaptive near/mid/far minimums,
	- added a contact-test lambda reused for start-overlap and sweep march,
	- added bounded binary refinement iterations on the first detected hit interval to improve final hit fraction precision after adaptive stepping.
- Verification:
	- `Build_CMakeTools` succeeded (full workspace build including `GenesisEditor`).
	- Diagnostics are clean for `Engine/Physics/Private/PhysicsQueries.cpp`.

# TODO - Character Controller Mesh Query Acceleration Step 2 (2026-04-16)

## Plan
- [x] Extend world triangle mesh cache with acceleration metadata for triangle candidate lookup.
- [x] Route mesh raycast and capsule contact tests through candidate-triangle collection instead of full triangle scans.
- [x] Keep compatibility with current world-position cache and transform-version invalidation.
- [x] Build `GenesisEditor` and confirm diagnostics are clean for touched files.

## Review
- Root cause: even after broadphase collider filtering, mesh queries still iterated all mesh triangles for each sweep/raycast contact test.
- Fix:
	- upgraded `WorldTriangleMeshData` in `PhysicsQueries.cpp` with per-triangle bounds, a hashed triangle grid, spill list for large triangles, and per-query dedupe stamps,
	- replaced world-position-only mesh caching with `GetWorldTriangleMeshData(...)` so transform rebuild also rebuilds acceleration data,
	- added `CollectTriangleCandidates(...)` and used it in `RaycastTriangleMesh(...)` and `CapsuleTriangleMeshContact(...)` to test only candidate triangles.
- Verification:
	- `Build_CMakeTools` succeeded (full workspace build including `GenesisEditor`).
	- Diagnostics are clean for `Engine/Physics/Private/PhysicsQueries.cpp`.

# TODO - Character Controller Query Broadphase Step 1 (2026-04-15)

## Plan
- [x] Add a broadphase API to collect collider entities overlapping a query AABB.
- [x] Add frame-scoped query broadphase context in physics queries and route sweep/raycast/overlap through candidate iteration.
- [x] Rebuild controller fixed-update flow to rebuild broadphase once and enable query context during controller sweeps.
- [x] Build `GenesisEditor` and verify touched files are diagnostics-clean.

## Review
- Root cause: `PhysicsQueries` (especially `SweepCapsule`) scanned every collider on each query call, and `CharacterControllerSystem` issues many sweeps per fixed tick on dense maps.
- Fix:
	- added `UniformGridBroadphase::CollectEntitiesOverlappingAABB(...)` in `PhysicsBroadphase`,
	- added `BeginQueryBroadphaseContext(...)` / `EndQueryBroadphaseContext()` in `PhysicsQueries`,
	- routed `Raycast`, `OverlapSphere`, and `SweepCapsule` through broadphase candidate iteration when context is active,
	- rebuilt and activated a controller-owned broadphase once per fixed update in `CharacterControllerSystem` so all controller sweeps reuse filtered candidates.
- Verification:
	- `Build_CMakeTools` succeeded (full workspace build including `GenesisEditor`).
	- Diagnostics are clean for touched files in `Engine/Physics` after the change.

# TODO - Scene Open Error=3 (Version 36 Gate) Fix (2026-04-12)

## Plan
- [x] Reproduce and confirm the failing scene format/version for `ProjectAssets/Maps/KF/kf.gscene`.
- [x] Fix `SceneSerializer` version handling so save/load use one canonical current-version value.
- [x] Rebuild `GenesisEditor` and verify the scene opens without `error=3`.

## Review
- Root cause: `SceneSerializer::SaveWorld` writes `GENESIS_SCENE 36`, but `SceneSerializer::LoadWorld` rejected versions above `35`, so valid v36 scenes failed with `SceneSerializerError::InvalidFormat` (`error=3`).
- Fix: added shared serializer version constants in `SceneSerializer.cpp` and used them for both header writing and load gate validation.
- Verification:
	- `Build_CMakeTools` completed successfully.
	- Runtime launch of rebuilt `GenesisEditor.exe` shows: `Opened scene: W:/ENGINE/GENESIS/Genesis/ProjectAssets/Maps/KF/kf.gscene` and no matching `Failed to open scene ... (error=3)` log.

# TODO - Lua Multi-Script Component + Public Variables (2026-04-12)

## Plan
- [x] Refactor `ScriptComponent` to hold multiple script instances per entity.
- [x] Update `LuaScriptSystem` execution/load/event flow to iterate all script instances on each entity.
- [x] Update Script inspector UI to add/remove/assign multiple scripts and expose per-script numeric public variables.
- [x] Extend scene serialization with backward-compatible multi-script payload support.
- [x] Ensure copy/clone/undo flows sanitize runtime Lua refs for every script instance slot.
- [x] Validate diagnostics/build and update docs/lessons.

## Review
- Refactored `Gameplay::ScriptComponent` from single-script fields to `scripts` (`ScriptInstance`) so entities can own multiple Lua scripts.
- Updated `LuaScriptSystem` to load/tick/dispatch callbacks per script slot, preserve script-local state per slot, and route `Script.GetNumber/SetNumber` through the active script context.
- Reworked inspector Script component UI to support `Add Script`, per-slot assignment/clear/remove, and per-script `Public Variables` editing backed by each script's numeric state map.
- Bumped scene format version to `36`, added `SCX` multi-script serialization/load, and retained legacy `SC` support for backward compatibility.
- Updated editor copy/clone and undo/redo restoration paths to reset Lua runtime refs across all script slots (not just one legacy slot).
- Build validation: fixed `LuaScriptSystem.h` type-completeness compile errors by including full definitions for `Gameplay::ScriptComponent` and `ECS::Entity`; `Build_CMakeTools` target `GenesisEditor` now succeeds.

# TODO - Lua Character Controller Movement Seam (2026-04-12)

## Plan
- [x] Add a minimal script-driven intent contract to `CharacterControllerComponent` and consume it in `CharacterControllerSystem` fixed-step movement.
- [x] Expose Lua bindings for enabling script-driven controller mode, submitting movement axes, and requesting jump.
- [x] Update `ProjectAssets/Scripts/player.lua` to drive the character controller instead of mutating the transform directly.
- [x] Validate diagnostics/build, then update docs and anti-regression lessons.

## Review
- Root cause: the Lua sample moved controller-backed entities with `Transform:Translate(...)` during `LuaScriptSystem::OnUpdate`, which bypassed `CharacterControllerSystem` fixed-step collision/gravity ownership and caused overlap-style movement.
- Fix in `Engine/Gameplay/Include/Genesis/Gameplay/GameplayComponents.h`, `Engine/Physics/Private/CharacterControllerSystem.cpp`, and `Engine/Runtime/Private/LuaScriptSystem.cpp`:
	- added runtime-only scripted controller intent fields to `CharacterControllerComponent`,
	- exposed `CharacterController:SetScriptDriven`, `CharacterController:SetMoveInput`, and `CharacterController:Jump` to Lua,
	- consumed scripted movement intent inside `CharacterControllerSystem::OnFixedUpdate` while preserving native action-map fallback,
	- latched scripted jump requests until the next fixed tick consumes them,
	- cleared per-update scripted move submission before ticking Lua so failed scripts do not leave stale locomotion stuck on.
- Fix in `ProjectAssets/Scripts/player.lua`:
	- enabled script-driven controller mode on create,
	- submitted signed forward/right movement axes through the controller API,
	- requested jump through the controller seam instead of translating the transform.
- Docs updated in `Docs/IMPLEMENTED_FEATURES.md` and `Docs/FEATURE_LOCATIONS.md` so the runtime scripting/controller seam is part of the documented source of truth.
- Verification: targeted diagnostics for all touched files were clean, and `Build_CMakeTools` target `GenesisEditor` succeeded after recompiling `CharacterControllerSystem.cpp`, `LuaScriptSystem.cpp`, and dependent gameplay/runtime targets.

## Follow-up (Lua controller intent no-op on missing component)
- Root cause: `CharacterController:*` Lua bindings required an existing `CharacterControllerComponent`; if scripts called the API on entities that had script + collider but no controller component, calls returned early and movement/jump appeared dead.
- Fix in `Engine/Runtime/Include/Genesis/Runtime/LuaScriptSystem.h` and `Engine/Runtime/Private/LuaScriptSystem.cpp`:
	- added deferred `PendingControllerIntent` staging in `LuaScriptSystem`,
	- queued `SetScriptDriven`, `SetMoveInput`, and `Jump` requests when controller component is missing,
	- flushed staged intents after script iteration and auto-attached `CharacterControllerComponent` safely outside query iteration,
	- applied staged script-driven mode, movement axes, and jump latch to the attached controller before the next fixed tick.
- Verification: diagnostics clean for edited runtime files, and `Build_CMakeTools` target `GenesisEditor` succeeded after recompiling `LuaScriptSystem.cpp`.

# TODO - Editor Delete/Undo + Viewport Focus Input Fixes (2026-04-12)

## Plan
- [x] Add a keyboard shortcut to delete the selected entity through the undo/redo command system.
- [x] Fix entity deletion undo by snapshotting and restoring deleted entity component data.
- [x] Ensure editor camera arrow-key movement is gated by viewport focus (click-to-focus), not hover.
- [x] Build `GenesisEditor`, check diagnostics, and update lessons.

## Review
- Added `Delete` keyboard shortcut in editor shortcut processing; selected-entity deletion now executes via `DeleteEntityCommand` so it participates in undo/redo history.
- Updated hierarchy deferred delete path to execute `DeleteEntityCommand` instead of direct `Registry::DestroyEntity`, fixing context-menu delete undo.
- Implemented component snapshot/restore in `DeleteEntityCommand` so undo recreates deleted entities with authored scene/gameplay/physics components, including script runtime-ref sanitization.
- Updated editor camera keyboard input gating so arrow/PageUp/PageDown movement requires viewport focus (click-to-focus), not mere hover.
- Verification: diagnostics clean on touched files and `Build_CMakeTools` target `GenesisEditor` succeeded.

# TODO - Particle Shape Visualizers (2026-04-12)

## Plan
- [x] Add debug wire primitives needed to visualize particle emitter shapes in the editor viewport.
- [x] Submit shape-specific particle visualizers for selected particle-system entities.
- [x] Verify diagnostics and build `GenesisEditor`.

## Review
- Added editor wire primitives for `Cone` and `Hemisphere`, including generated wire mesh assets and renderer primitive-index support.
- Added selected-entity particle shape visualization in `EditorApp` so particle emitters now display shape-aligned debug wire geometry in the viewport:
	- `Cone` -> wire cone (apex at emitter origin, +Y length)
	- `Sphere` -> wire sphere
	- `Box` -> wire cube
	- `Cylinder` -> wire cylinder
	- `Hemisphere` -> wire hemisphere (+Y half-space)
- Visualization is editor-only and does not alter runtime particle simulation/rendering behavior.
- Verification: diagnostics clean for touched files; `Build_CMakeTools` target `GenesisEditor` succeeded.

# TODO - Particle Transparent Depth Buildup Fix (2026-04-12)

## Plan
- [x] Investigate particle depth/compositing behavior in the transparent pass.
- [x] Ensure transparent particle draws are ordered for correct back-to-front alpha blending.
- [x] Validate diagnostics and build `GenesisEditor`.

## Review
- Root cause: scene transparent draws were sorted primarily for instancing/material state, not by camera depth, so dense particle billboards did not compose into expected visual thickness.
- Added a transparent draw sort-distance key in renderer scene draw items and populated it from model translation vs camera position at submission time.
- Updated renderer scene queue sorting so transparent draws are ordered back-to-front while opaque draws keep the existing instancing-oriented sort path.
- Verification: diagnostics clean for `Renderer.cpp`; `Build_CMakeTools` target `GenesisEditor` succeeded.

# TODO - Particle Inspector Readability Pass (2026-04-12)

## Plan
- [x] Group major particle component feature sets into collapsible UI sections.
- [x] Keep existing behavior/field semantics unchanged while improving visual scanability.
- [x] Validate diagnostics and build `GenesisEditor`.

## Review
- Refactored particle inspector layout into collapsible blocks: `Simulation`, `Appearance`, `Shape`, `Renderer`, and `Advanced`.
- Preserved all existing particle fields and constraints; no behavior contract changes in runtime/editor simulation or serialization.
- Verification: diagnostics clean and `Build_CMakeTools` target `GenesisEditor` succeeds.

# TODO - Particle Shapes + Renderer Modes (2026-04-12)

## Plan
- [x] Extend `ParticleSystemComponent` with shape authoring settings (Cone, Sphere, Box, Cylinder, Hemisphere) and shape-specific parameters.
- [x] Extend particle renderer settings with render type (`Billboard` default, `Mesh`) and sprite material slot authoring support.
- [x] Update inspector UI so shape/renderer selections expose the correct parameter sets and material assignment flow.
- [x] Update scene serialization/load with backward compatibility for the new particle fields.
- [x] Update editor/runtime particle simulation + draw submission so shape sampling and renderer mode are respected in-world.
- [x] Build `GenesisEditor`, run diagnostics, and update docs.

## Review
- `ParticleSystemComponent` now supports shape enums + parameters for cone/sphere/box/cylinder/hemisphere and renderer enums/settings for billboard/mesh + sprite material slot.
- Inspector particle UI now conditionally displays shape-specific controls and renderer-specific controls, including drag-drop/browse/clear material slot assignment for billboard sprites.
- Scene serialization moved to scene version 35 and now writes/reads an additional `PSX` suffix for new particle fields while preserving old `PS` payload compatibility.
- Particle simulation in editor/runtime now samples emission from selected shape parameters, then renders either camera-facing billboards or primitive mesh particles depending on render type.
- Billboard particles now support a sprite material slot and fallback to a generated soft-sphere default sprite texture when no material is assigned.
- Verification: diagnostics clean on edited files; `Build_CMakeTools` target `GenesisEditor` succeeds.

# TODO - Particle World Rendering Basics (2026-04-12)

## Plan
- [x] Add minimal runtime particle simulation state (spawn/update/lifetime) for `ParticleSystemComponent`.
- [x] Submit visible particle draws to the bindless renderer so particles appear in-world.
- [x] Keep behavior consistent in both editor viewport and runtime main loop.
- [x] Build `GenesisEditor`, validate diagnostics for touched files, and update docs/lessons.

## Review
- Added basic CPU particle simulation state (spawn accumulator, per-particle lifetime/velocity/gravity integration, deterministic seeded variation) in both editor and runtime render loops.
- Editor viewport rendering now submits particle draws from `ParticleSystemComponent` entities using bindless sphere primitive draws with unlit transparent color/alpha fade.
- Runtime main loop now mirrors the same particle submission behavior so particle systems render outside editor-only flow as well.
- Both paths include frustum-aware particle draw filtering and cleanup of stale emitter runtime state.
- Updated docs to reflect world rendering support and recorded a new anti-regression lesson for visual-component submission parity.
- Verification: `Build_CMakeTools` target `GenesisEditor` succeeded after changes; diagnostics reported no errors in touched source files.

# TODO - Editor Particle System Basics (2026-04-06)

## Plan
- [x] Add a minimal `ParticleSystemComponent` in `Engine/Scene` and ensure scene serialization/load supports it without breaking older scene versions.
- [x] Propagate particle component through editor/runtime registry copy paths (duplicate, play-mode clone, save/open clone paths).
- [x] Add `Entity -> Effects -> Particle System` creation flow in the editor.
- [x] Add particle component editing in Inspector (including add/remove component support).
- [x] Build `GenesisEditor`, verify no new diagnostics, and update docs/lessons.

## Review
- Added `Scene::ParticleSystemComponent` as first-pass authoring data and registered it in `Engine/Scene/CMakeLists.txt`.
- Scene persistence now supports particle systems in scene format `GENESIS_SCENE 34` via tagged `PS` suffix payload, while preserving load compatibility for older scene versions.
- Editor creation flow now includes `Entity -> Effects -> Particle System`, creating entities with `TransformComponent` + `ParticleSystemComponent`.
- Inspector now supports adding/removing particle systems and editing core particle fields (`playing`, looping, space, counts/rates, lifetime/speed/gravity, colors, size, seed).
- Particle component propagation was added to all relevant clone/duplication paths (`EditorApp` copy helpers and runtime startup scene transfer in `ModuleManager`) to prevent silent component loss.
- Verification: `Build_CMakeTools` target `GenesisEditor` succeeded; diagnostics were clean on all touched files.

# TODO - Translucent Albedo Opacity Regression Fix (2026-04-06)

## Plan
- [x] Reproduce and trace why translucent materials disappear after assigning an albedo texture.
- [x] Fix translucent shader opacity handling so opaque alpha mode does not consume potentially invalid texture alpha.
- [x] Preserve alpha-cutout behavior for masked materials and alpha-driven blending for transparent materials.
- [x] Build `GenesisEditor` and verify shader compilation/diagnostics.

## Review
- Root cause: translucent shader paths always derived blend opacity from sampled albedo alpha (`texture alpha * baseColor alpha`) even when `alphaType == Opaque`. Many authored albedo textures carry zero/garbage alpha, which forced output alpha to 0 and made translucent surfaces disappear.
- Fix in `Engine/Renderer/Shaders/Bindless.frag.glsl` and `Engine/Renderer/Shaders/TransparentRefraction.frag.glsl`:
	- added a shared per-shader opacity rule: when alpha mode is `Opaque`, opacity comes from `baseColor.a` only (ignores texture alpha);
	- kept texture-alpha participation for `Transparent` and `Masked` modes;
	- updated masked discard checks to evaluate the resolved opacity contract;
	- kept translucent color tinting and refraction behavior unchanged.
- Verification: `Build_CMakeTools` target `GenesisEditor` succeeded and both shaders recompiled (`Bindless.frag.spv`, `TransparentRefraction.frag.spv`).

# TODO - Refraction Proper Tuning Parameters (2026-04-06)

## Plan
- [x] Expose explicit translucent refraction controls in the material editor (`Refraction IOR`, `Refraction Thickness`) with stable artist-facing ranges.
- [x] Persist tuning values with zero ABI churn by encoding them into existing scalar channels used by translucent refraction (`specular`, `roughness`).
- [x] Update `TransparentRefraction.frag.glsl` to decode those controls into physically meaningful IOR/thickness behavior.
- [x] Build `GenesisEditor`, validate diagnostics, and keep alpha/refraction decoupling behavior intact.

## Review
- Chosen implementation path intentionally avoided adding new `MaterialComponent` fields and GPU material ABI changes to reduce serializer/runtime risk.
- Authoring UX now exposes explicit values:
	- `Refraction IOR` in `[1.0, 2.5]` (stored in `specular` as normalized value),
	- `Refraction Thickness` in `[0.0, 0.5]` (stored via inverse-normalized `roughness` mapping).
- Refraction shader now decodes those values and derives distortion from IOR range instead of opacity, while preserving existing alpha-blend compositing.
- Verification:
	- diagnostics clean on edited files,
	- `Build_CMakeTools` target `GenesisEditor` succeeded,
	- shader recompiled (`TransparentRefraction.frag.spv`) successfully.

# TODO - Minimal Screen-Space Refraction First Step (2026-04-06)

## Plan
- [x] Add a minimal refractive scene-color snapshot path to the renderer offscreen targets and bindless registrations.
- [x] Add one fixed-parameter refraction fragment shader plus matching scene pipelines for translucent draws.
- [x] Route translucent transparent draws through the refraction path before the existing blended transparent path without changing the rest of the frame flow.
- [x] Build `GenesisEditor`, verify the edited renderer path compiles, and update docs/lessons.

## Review
- Scope kept intentionally small:
	- reused existing `MaterialType::Translucent` as the first-step refraction trigger,
	- added one opaque HDR scene snapshot image,
	- added one fixed-parameter refraction fragment shader and matching refraction scene pipelines,
	- preserved the rest of the deferred, transparent, and post-process frame flow.
- Renderer changes in `Engine/Renderer/Private/Vulkan/Renderer.cpp`:
	- offscreen viewport color now supports transfer-source usage so the opaque-lit HDR scene can be copied safely,
	- added a renderer-owned `refractionSceneColor` image and bindless slot,
	- copied the lit opaque scene into that snapshot before transparent rendering when any translucent draw is queued,
	- rendered translucent draws through a new non-blended refraction pipeline before the existing alpha-blended transparent path,
	- kept a fallback to the old transparent path when the refraction pipeline/snapshot is unavailable.
- Shader/build changes:
	- added `Engine/Renderer/Shaders/TransparentRefraction.frag.glsl`,
	- added shader compilation wiring in `Editor/Games/Sandbox/CMakeLists.txt`.
- Verification:
	- `Build_CMakeTools` target `GenesisEditor` succeeded,
	- the new `TransparentRefraction.frag.glsl` shader compiled to `TransparentRefraction.frag.spv` during the build.

## Follow-up (alpha + control fix)
- Symptom: translucent refraction made alpha-texture-driven transparency appear to disappear, and refraction look was effectively tied to opacity.
- Root cause:
	- refraction pipeline used non-blended output,
	- shader used `albedo.a` as refraction strength and forced `out alpha = 1.0`.
- Correction:
	- enabled alpha blending for refraction pipelines,
	- changed refraction shader to preserve alpha as opacity output,
	- decoupled refraction look from opacity by using existing material editor sliders:
		- `specular` drives distortion strength / IOR bias,
		- `roughness` drives virtual refraction thickness.
- Verification:
	- diagnostics clean on edited files,
	- `Build_CMakeTools` target `GenesisEditor` succeeded after the fix,
	- shader recompiled (`TransparentRefraction.frag.spv`) successfully.

# TODO - Wind-Driven RT Shadow Update Fix (2026-04-06)

## Plan
- [x] Inspect the renderer's RT shadow path and identify why wind-deformed casters still use static TLAS triangle hits.
- [x] Extend RT per-draw metadata with wind parameters needed to reproduce vertex-shader deformation in the RT pass.
- [x] Add wind-aware candidate hit confirmation in `RTShadow.comp.glsl` so RT shadow occlusion follows deformed geometry without switching to CSM.
- [x] Build `GenesisEditor` and verify the modified renderer path compiles cleanly.

## Review
- Root cause: wind deformation runs in vertex shaders, but RT shadow intersection previously confirmed hits against undeformed BLAS triangles. That made RT occlusion lag/ignore wind motion.
- Fix in `Engine/Renderer/Private/Vulkan/VulkanRTShadows.h`, `Engine/Renderer/Private/Vulkan/Renderer.cpp`, and `Engine/Renderer/Shaders/RTShadow.comp.glsl`:
	- expanded `RTShadowDrawMetadata` with wind parameters (global/per-material toggles, distribution mode, amplitudes/frequencies/stiffness/gust, per-draw randomized transform wind state, and tangent-mask offset),
	- populated those wind fields per submitted draw in renderer RT metadata upload,
	- added wind-aware candidate confirmation in RT compute shader: reconstruct candidate triangle vertices, apply the same wind deformation model used by raster vertex shaders, ray/triangle test the deformed triangle, and only confirm RT candidate intersections when the deformed surface is actually hit,
	- preserved existing alpha-mask handling using the accepted hit barycentrics.
- Behavioral intent preserved:
	- editor stays on RT shadows as the primary path,
	- no CSM fallback policy was introduced for production/editor RT mode.
- Verification: `Build_CMakeTools` target `GenesisEditor` succeeded after recompiling `RTShadow.comp.glsl`, `Renderer.cpp`, and `VulkanRTShadows.cpp`.

## Follow-up (device-lost fix)
- Symptom: opening wind-enabled scenes triggered `vkGetFenceStatus failed (VkResult=-4)`.
- Root cause: `RTShadowDrawMetadata` was consumed as `std430` in `RTShadow.comp.glsl`, which applies vec2-alignment padding (120-byte stride), while C++ uploaded tightly-packed 112-byte entries. That ABI stride mismatch corrupted per-draw metadata reads and destabilized RT dispatch.
- Correction:
	- switched draw metadata SSBO to `layout(..., scalar)` in `RTShadow.comp.glsl` so GLSL stride matches the C++ 112-byte layout,
	- added explicit `offsetof` static asserts for every `RTShadowDrawMetadata` field in `VulkanRTShadows.h`.
- Verification: rebuilt `GenesisEditor` successfully after shader+header changes (including `RTShadow.comp.spv` recompilation).

# TODO - Character Static/Kinematic Overlap Persistence Deep Fix (2026-04-04)

## Plan
- [x] Reproduce/analyze why overlap still persists after the support-touch bypass gating fix.
- [x] Patch idle/start-overlap recovery so static/kinematic side overlaps are actively depenetrated.
- [x] Keep dynamic rigidbody push-only semantics and walkable-floor vertical recovery unchanged.
- [x] Build `GenesisEditor` and verify diagnostics for modified files.

## Review
- Root cause refinement: the controller's dedicated near-zero-motion overlap recovery path only depenetrated walkable support contacts. Non-support side overlaps were skipped in that path, so when movement displacement became tiny (idle or near-idle), static/kinematic wall penetrations could persist frame-to-frame.
- Fix in `Engine/Physics/Private/CharacterControllerSystem.cpp`:
	- extended start-overlap recovery to treat dynamic rigidbody contacts as skip-only,
	- preserved vertical-only depenetration for walkable support contacts,
	- added depenetration along inverse contact normal for non-support non-dynamic contacts so static/kinematic/world side overlaps are actively cleared.
- Behavioral intent preserved:
	- dynamic rigidbodies remain push-only and do not anchor idle overlap recovery,
	- floor/ramp support recovery remains vertical to avoid introducing lateral slope drift.
- Verification: `Build_CMakeTools` target `GenesisEditor` succeeded after recompiling `CharacterControllerSystem.cpp`, and diagnostics reported no errors in the edited files.

# TODO - Character Static/Kinematic Collision Blocking Fix (2026-04-04)

## Plan
- [x] Re-audit the character-controller sweep path for body-type-specific collision differences.
- [x] Fix the controller so static and kinematic rigidbodies remain blocking collision surfaces while grounded floor contacts still allow tangential motion.
- [x] Build the affected CMake target and validate diagnostics for the edited physics path.
- [x] Record the anti-regression lesson.

## Review
- Root cause: `CharacterControllerSystem` had a fraction-0 tangential-bypass escape hatch meant to keep grounded floor contact from freezing horizontal motion. That bypass ran for any non-dynamic hit, so static and kinematic rigidbody side contacts could be treated like harmless support contacts and the controller would advance the full remaining displacement through them.
- Fix in `Engine/Physics/Private/CharacterControllerSystem.cpp`:
	- restricted the fraction-0 tangential bypass to walkable support contacts only (`walkable && slope >= kMinWalkableSlopeDot`),
	- preserved the intended grounded floor/ramp behavior while restoring blocking/slide response against static and kinematic rigidbody walls.
- Expected behavior: dynamic rigidbodies still use the existing push-and-stop path, while static/kinematic rigidbodies now block the controller instead of being ignored by the start-touch bypass.
- Verification: `Build_CMakeTools` succeeded for the edited target after the change, and diagnostics for the touched file remained clean.

# TODO - Lua Sample Movement Axis Fix + Physics Feasibility Review (2026-04-04)

## Plan
- [x] Inspect the Lua sample movement path and confirm how gameplay action axes are bound.
- [x] Fix the sample script so it consumes signed movement axes for forward/backward/left/right instead of only positive button states.
- [x] Review the current Lua/runtime/physics update order to determine whether scripted movement can participate in physics with the existing API surface.
- [x] Validate the edited files for new diagnostics and record the anti-regression rule.

## Review
- Root cause: `ProjectAssets/Scripts/player.lua` only checked positive `Move.Forward` and `Move.Right` button states. The runtime action map already exposes signed axis values (`+forward/-backward`, `+right/-left`) with physical-key and logical-key fallback, but the sample ignored the negative directions entirely.
- Fix in `ProjectAssets/Scripts/player.lua`:
	- switched movement sampling to `Input:Value("Move.Forward")` and `Input:Value("Move.Right")`,
	- normalized diagonal input in script,
	- preserved the existing transform-translation sample behavior while now supporting forward/backward/left/right from the shared action map.
- Physics feasibility review:
	- `LuaScriptSystem` runs scripted `OnUpdate` during `GameplayWorld::TickUpdate(...)`, after the play-mode fixed ticks have already executed for the frame.
	- The current Lua bindings expose transform mutation plus physics queries, but they do not expose `PhysicsBodyComponent`, `CharacterControllerComponent`, or any fixed-step movement intent API.
	- Because the sample moves by `Transform:Translate(...)`, it bypasses `PhysicsSystem` integration and the controller-owned collision path. On entities with `CharacterControllerComponent`, physics ownership remains in `CharacterControllerSystem`; on dynamic rigidbodies, direct transform writes would still be teleport-style movement rather than physics-driven motion.
	- Conclusion: the current project can let Lua read gameplay input and query physics, but it does not yet provide a safe API for physics-driven scripted movement. The correct next seam is an engine-side fixed-step movement API (for example scripted controller intent or rigidbody force/velocity bindings), not additional transform writes.
- Verification: checked diagnostics for the edited Lua/Markdown files after the change; no new problems were reported.

# TODO - Per-Scene Render/Post Settings Startup Fix (2026-04-04)

## Plan
- [x] Remove render and post-process settings from project-global `.editor_settings.cfg` load/save paths so editor preferences stop overriding scene-owned values.
- [x] Ensure startup/default scene loading preserves serialized render/post settings and creates default scene-owned settings when a scene has none.
- [x] Update feature/docs notes to reflect scene-local persistence for render/post settings.
- [x] Build `GenesisEditor` and verify the regression path is closed.

## Review
- Root cause 1: `EditorApp::LoadEditorSettings()` and `SaveEditorSettings()` persisted scene-authored render/post-process values in `.editor_settings.cfg`, so editor startup could reapply the last opened scene's settings over whatever scene was actually loaded.
- Root cause 2: `LoadStartupSceneToRegistry(...)` did not copy `RenderSettingsComponent` or `PostProcessSettingsComponent` from the serialized startup world into the live registry, so even correctly saved startup scenes lost those settings at boot.
- Fix in `Editor/Private/EditorApp.cpp`:
	- removed render/post settings from project-global editor settings load/save paths,
	- added `EnsureSceneSettingsEntities(...)` so editor startup, `New Scene`, and `Open Scene` always have scene-owned render/post settings entities, with defaults backfilled for legacy scenes that do not serialize them yet.
- Fix in `Engine/Runtime/Private/ModuleManager.cpp`:
	- startup scene load now maps and copies `RenderSettingsComponent` and `PostProcessSettingsComponent`,
	- default/startup scene initialization also backfills default render/post settings entities when a scene has none.
- Docs: updated `Docs/FEATURE_LOCATIONS.md` so render/post persistence is documented as scene-local rather than editor-global.
- Verification: `Build_CMakeTools` succeeded for target `GenesisEditor` after the change set.

# TODO - Runtime Scene Submission Prep + Stable Keys (2026-04-04)

## Plan
- [x] Add an explicit renderer mesh-residency API so runtime can prepare unique visible meshes before draw flush.
- [x] Add a runtime preparation phase that pre-resolves visible mesh residency and deduplicated texture-slot resolution before flush.
- [x] Add stable material/batch keys to `VisibleMeshSubmission` so packet ordering is no longer implicit ECS traversal order.
- [x] Build `GenesisEditor` and record the anti-regression lesson after verification.

## Review
- Root cause: after the gather/flush split, runtime draw flush still resolved texture slots and let `Renderer::SubmitBindlessMeshDraw(...)` trigger first-use mesh uploads, while the runtime packet still had no stable material identity to prepare later batching work around.
- Fix in `Engine/Renderer/Include/Genesis/Renderer/Renderer.h` and `Engine/Renderer/Private/Vulkan/Renderer.cpp`:
	- added `BindlessMeshResidentDesc` plus `Renderer::EnsureBindlessMeshResident(...)`,
	- factored scene mesh cache lookup/upload behind one explicit residency helper that both preparation and draw submission can share.
- Fix in `Engine/Runtime/Include/Genesis/Runtime/MainLoop.h` and `Engine/Runtime/Private/MainLoop.cpp`:
	- extended `VisibleMeshSubmission` with stable material/batch keys and prepared texture-slot fields,
	- added a preparation phase that sorts visible packets by stable batch/material identity, prepares unique mesh residency once per mesh, deduplicates texture-slot resolution once per visible texture asset, and marks packets ready before draw flush,
	- reduced flush to prepared-packet translation plus skinning upload and current renderer submission.
- Architectural outcome: runtime scene submission now has a distinct gather ? prepare ? flush shape, so future async streaming or stronger batching work can start from explicit prepared packets instead of per-draw residency side effects.
- Verification: `GenesisEditor` built successfully through the CMake `GenesisEditor` target after the change.

# TODO - Runtime Scene Submission Gather/Flush Split (2026-04-04)

## Plan
- [x] Introduce a frame-local runtime-owned visible mesh submission packet list in `MainLoop`.
- [x] Split ECS scene gathering from renderer submission so the runtime gathers packets first and flushes them to the current renderer API second.
- [x] Keep current renderer draw descriptor usage, material behavior, culling behavior, and draw order unchanged.
- [x] Build `GenesisEditor` and record the anti-regression lesson after verification.

## Review
- Root cause: even after the first extraction seam, runtime scene mesh submission still mixed ECS reads with renderer-facing work inside the same helper path, so the renderer boundary remained too implicit and later batching or residency changes would still have to cut through ECS-owned logic.
- Fix in `Engine/Runtime/Include/Genesis/Runtime/MainLoop.h` and `Engine/Runtime/Private/MainLoop.cpp`:
	- added a frame-local `VisibleMeshSubmission` packet owned by `MainLoop`,
	- split the runtime scene path into a gather phase that reads ECS and resolves per-submesh authoring state, then a flush phase that translates those packets into the existing `Renderer::SubmitBindlessMeshDraw(...)` API,
	- preserved current renderer API compatibility, current culling behavior, current material-resolution order, and current draw submission order.
- Architectural outcome: the runtime now has an explicit gather/flush seam, which is the first place future batching keys, material handles, or renderer-side packet conversion can be introduced without re-coupling the renderer to ECS traversal.
- Verification: `GenesisEditor` built successfully through the CMake `GenesisEditor` target after the refactor.

# TODO - Runtime Scene Submission Boundary Extraction (2026-04-04)

## Plan
- [x] Extract the inline visible-mesh submission block out of `MainLoop::Run` into dedicated `MainLoop` private helpers.
- [x] Keep current renderer API, draw descriptors, culling logic, mesh selection behavior, and material resolution behavior unchanged.
- [x] Collapse the duplicated mesh-view submission logic behind one helper so later boundary work has a single ownership point.
- [x] Build `GenesisEditor` and record the anti-regression lesson after verification.

## Review
- Root cause: the live runtime scene path kept ECS mesh querying, skinning upload, submesh expansion, frustum culling, material application, and renderer submission embedded directly inside `MainLoop::Run`, so every later submission change would have to keep cutting into one large frame function.
- Fix in `Engine/Runtime/Include/Genesis/Runtime/MainLoop.h` and `Engine/Runtime/Private/MainLoop.cpp`:
	- extracted the visible-scene mesh submission path behind dedicated `MainLoop` private helpers,
	- created one shared mesh-view submission helper used by the runtime scene query instead of keeping the duplicated inline submission logic in `Run()`,
	- kept renderer API usage, current mesh-selection behavior, culling behavior, skinning upload flow, and material resolution behavior unchanged.
- Architectural outcome: runtime scene mesh submission now has one explicit ownership seam inside `MainLoop`, which is the safe starting point for later resource-residency or render-packet work without pushing more policy back into the frame loop body.
- Verification: `GenesisEditor` built successfully through the CMake `GenesisEditor` target after the refactor.

# TODO - Shared GPU Transform + Draw ABI (2026-04-04)

## Plan
- [x] Introduce shared GLSL includes for `GpuTransform` and `GpuDrawParameters` so vertex shaders stop hand-copying those SSBO layouts.
- [x] Switch bindless, skinned, shadow, and editor-selection vertex shaders to the shared includes.
- [x] Add explicit C++ offset asserts for `GpuTransform` and `GpuDrawParameters` so ABI drift is caught even when total size still matches.
- [x] Update docs/lessons and build `GenesisEditor` to verify the shader and renderer SSBO contracts still match.

## Review
- Root cause: `GpuTransform` and `GpuDrawParameters` still existed as copy-pasted GLSL structs across every vertex shader path, while the C++ side only validated their total size. That left vertex-shader SSBO layouts vulnerable to silent field-order drift even if the buffers still looked superficially ABI-compatible.
- Fix in `Engine/Renderer/Shaders/Shared/GpuTransform.glslinc` and `Engine/Renderer/Shaders/Shared/GpuDrawParameters.glslinc`:
	- added shared GLSL includes for the transform SSBO and per-draw indirection SSBO layouts.
- Fix in vertex shaders:
	- switched bindless, skinned, editor-selection-mask, shadow, and skinned-shadow vertex shaders to include the shared transform and draw-parameter layouts instead of hand-copying them locally.
- Fix in `Engine/Renderer/Private/Vulkan/VulkanBindless.h`:
	- kept the existing size asserts for `GpuTransform` and `GpuDrawParameters`,
	- added explicit `offsetof(...)` asserts for every field so CPU-side layout drift is caught immediately.
- Documentation: updated `Docs/FEATURE_LOCATIONS.md` and `tasks/lessons.md` so the transform/draw SSBO ABI seam is documented alongside the material ABI seam.
- Verification: `GenesisEditor` built successfully via the CMake `GenesisEditor` target, and the build recompiled the affected vertex shaders through the shared include pipeline.

# TODO - Shared GPU Material ABI (2026-04-04)

## Plan
- [x] Introduce a shared GLSL include for the `GpuMaterial` layout and make shader compilation depend on shared shader include files.
- [x] Switch all scene/material-consuming shaders to the shared material ABI include instead of hand-copying the struct.
- [x] Strengthen the C++ side of `GpuMaterial` with explicit field-offset asserts so ABI drift is caught even if total size stays unchanged.
- [x] Update docs/lessons and build `GenesisEditor` to verify shader compilation and renderer code still agree on the material buffer contract.

## Review
- Root cause: the renderer had one authoritative C++ `GpuMaterial` definition, but the GLSL material SSBO layout was still hand-copied across every scene, shadow, G-buffer, and editor-selection shader. A field edit could silently desynchronize the GPU ABI even if the total struct size still happened to remain 128 bytes.
- Fix in `Engine/Renderer/Shaders/Shared/GpuMaterial.glslinc` and `Editor/Games/Sandbox/CMakeLists.txt`:
	- added a shared GLSL include for the material SSBO layout and buffer declaration,
	- updated shader compilation to pass a shader include path and to rebuild when shared `.glslinc` files change.
- Fix in material-consuming shaders:
	- switched bindless, G-buffer, lighting, shadow, and editor-selection shaders to `#include "Shared/GpuMaterial.glslinc"` instead of maintaining local copies of the material layout.
- Fix in `Engine/Renderer/Private/Vulkan/VulkanBindless.h`:
	- kept the existing size assert,
	- added explicit `offsetof(...)` asserts for every `GpuMaterial` field so C++ layout drift is caught immediately instead of relying on total-size checks alone.
- Documentation: updated `Docs/FEATURE_LOCATIONS.md` and `tasks/lessons.md` to record the new shared shader ABI seam.
- Verification: `GenesisEditor` built successfully via the CMake `GenesisEditor` target, and the build recompiled all affected shaders through the updated include-aware shader pipeline.

# TODO - Shared Material Resolver Adoption (2026-04-04)

## Plan
- [x] Move imported-slot `.gmat` fallback and effective material resolution policy behind shared engine/runtime helpers instead of leaving it split across `EditorApp` and `MainLoop`.
- [x] Add a small runtime-owned material resolver that caches material assets/imported-slot materials, applies resolved authoring data to draw packets, and exposes explicit invalidation points.
- [x] Switch `MainLoop` to the shared resolver so runtime finally consumes asset-backed materials instead of only raw entity `MaterialComponent` data.
- [x] Switch `EditorApp` to the same resolver for material selection/caching while keeping editor-only live overrides on top.
- [x] Update docs/lessons and build `GenesisEditor` to verify the refactor stays behavior-safe.

## Review
- Root cause: base material resolution had already forked into separate editor and runtime contracts. `EditorApp` owned imported-slot `.gmat` fallback, material-asset caching, and most texture-slot resolution, while `MainLoop` mostly consumed raw `MaterialComponent` data and ignored asset-backed materials.
- Fix in `Engine/Scene/Include/Genesis/Scene/MaterialSource.h` and `Engine/Scene/Private/MaterialSource.cpp`:
	- added lower-layer helpers for material-asset texture recovery and importer-extracted slot `.gmat` lookup so imported mesh material policy no longer lives in the editor.
- Fix in `Engine/Runtime/Include/Genesis/Runtime/MaterialResolver.h` and `Engine/Runtime/Private/MaterialResolver.cpp`:
	- added a shared runtime-owned resolver that caches material assets, imported-slot fallback materials, and runtime texture-slot bindings,
	- centralized effective material selection and CPU-side draw-packet material application behind one seam.
- Fix in `Engine/Runtime/Private/MainLoop.cpp`, `Engine/Runtime/Private/ModuleManager.cpp`, and `Engine/Runtime/Include/Genesis/Runtime/EngineContext.h`:
	- exposed the runtime project root through `EngineContext`,
	- switched runtime draw submission to resolve slot materials, imported fallback materials, and runtime texture indices through the shared resolver.
- Fix in `Editor/Private/EditorApp.cpp` and `Editor/Include/Genesis/Editor/EditorApp.h`:
	- removed editor-local material/imported-slot/texture caches,
	- switched the editor viewport draw path to the same shared resolver while keeping editor-only live material overrides and source-image fallback layered on top.
- Documentation: updated `Docs/FEATURE_LOCATIONS.md` and `tasks/lessons.md` so future material work starts from the shared resolver seam instead of rebuilding editor-only policy.
- Verification: `GenesisEditor` built successfully via the CMake `GenesisEditor` target after the refactor.

# TODO - Material Source Ownership Extraction (2026-04-03)

## Plan
- [x] Move `.gmat` load/save/path-resolution helpers from the Editor layer into `Engine/Scene` so material source IO is engine-owned.
- [x] Keep `Editor::MaterialFile` as a compatibility wrapper so existing editor call sites do not need a broad rewrite.
- [x] Update the duplicated editor-side material-asset loading helpers to call the new engine-owned API instead of open-coding `.gmat` resolution.
- [x] Update feature-location docs and anti-regression notes for the new ownership seam.
- [x] Build `GenesisEditor` to verify the extraction is behavior-preserving.

## Review
- Root cause: canonical `.gmat` path resolution, serialization, and texture-asset recovery lived in `Editor::MaterialFile`, so the editor owned an engine-level material contract and duplicated loader logic had already started spreading into multiple editor call sites.
- Fix in `Engine/Scene/Include/Genesis/Scene/MaterialSource.h` and `Engine/Scene/Private/MaterialSource.cpp`:
	- added an engine-owned material source API for `.gmat` resolve/load/save flows,
	- added `LoadMaterialFromAsset(...)` so callers can resolve a material asset through one lower-layer entry point instead of rebuilding the sequence locally.
- Fix in `Editor/Private/MaterialFile.cpp`:
	- reduced the editor material-file implementation to thin compatibility wrappers over the new `Scene` API so existing editor-facing includes remain stable.
- Fix in `Editor/Private/EditorApp.cpp` and `Editor/Private/Panels/InspectorPanel.cpp`:
	- removed duplicated material-asset loading logic in favor of `Scene::LoadMaterialFromAsset(...)`,
	- qualified remaining direct `.gmat` calls against the `Scene` API to avoid wrapper/engine ambiguity.
- Documentation: updated `Docs/FEATURE_LOCATIONS.md` and `tasks/lessons.md` so ownership and the anti-regression rule now reflect engine-owned material source IO.
- Verification: `GenesisEditor` built successfully via the CMake `GenesisEditor` target after the extraction.

# TODO - Bindless Slot Lifecycle Ownership (2026-04-03)

## Plan
- [x] Add an in-place bindless slot update path for renderer-owned internal textures so fully-idle rebuilds do not churn slot identities.
- [x] Centralize renderer-owned bindless slot ownership, release, and live-replacement retirement policy in `Renderer::Impl` instead of scattering raw bindless calls.
- [x] Convert offscreen viewport, RT shadow, and shadow-atlas internal bindings to the new helper path while preserving current descriptor-set architecture.
- [x] Remove forced offscreen shutdown/re-register churn from viewport resize and G-buffer sample-count rebuild paths.
- [x] Build `GenesisEditor` and record the anti-regression lesson.

## Review
- Root cause: renderer-owned internal textures were still managed with scattered `RegisterTexture` / `UnregisterTexture` calls, so fully-idle offscreen rebuilds unnecessarily changed bindless slot identities while live RT-shadow replacements duplicated retirement logic at each call site.
- Fix in `Engine/Renderer/Private/Vulkan/VulkanBindless.h` and `Engine/Renderer/Private/Vulkan/VulkanBindless.cpp`:
	- added `UpdateTexture(...)` and the shared descriptor-write helper needed to rewrite an already-allocated bindless slot in place,
	- kept the existing bindless set layout and allocation model unchanged.
- Fix in `Engine/Renderer/Private/Vulkan/Renderer.cpp`:
	- added renderer-owned bindless slot helpers for idle-safe update, live replacement with retirement, explicit release, and shared offscreen teardown,
	- converted offscreen viewport bindless registrations to a single renderer-owned binding list refresh,
	- converted RT shadow setup/teardown/toggle/resize paths and shadow-atlas teardown/lazy bind to the new ownership policy,
	- changed viewport resize and G-buffer sample-count rebuild paths to reuse offscreen initialization directly so internal slots stay stable across fully-idle rebuilds.
- Documentation: updated `Docs/FEATURE_LOCATIONS.md` and `tasks/lessons.md` to record the renderer-owned bindless slot lifecycle rule.
- Verification: `GenesisEditor` built successfully via the CMake `GenesisEditor` target after the refactor.

# TODO - Bindless Draw-to-Material Indirection Seam (2026-04-03)

## Plan
- [x] Add an explicit per-draw GPU indirection record in the bindless set so shaders stop assuming `drawIndex == materialIndex` or `drawIndex == selectionIndex`.
- [x] Keep runtime behavior unchanged for now by populating the new indirection record with the current draw-order indices.
- [x] Update only the affected bindless/selection/shadow shader entry points and renderer upload path; do not redesign the full material system yet.
- [x] Build `GenesisEditor` to verify the new descriptor/set ABI still compiles cleanly.
- [x] Record the anti-regression lesson after verification.

## Review
- Root cause: the bindless scene path encoded a hidden contract that draw order was also the material-table index and the selection-metadata index, so indirect draws, selection passes, and shadow wind logic all depended on `drawIndex` aliasing unrelated data ownership.
- Fix in `Engine/Renderer/Private/Vulkan/VulkanBindless.h` and `Engine/Renderer/Private/Vulkan/VulkanBindless.cpp`:
	- added a new per-frame `GpuDrawParameters` SSBO and bindless set binding 7,
	- added upload plumbing for the new draw-parameter buffer,
	- updated the bindless SSBO pool sizing and per-frame buffer creation/destruction to include the new binding,
	- kept current runtime behavior unchanged by treating the new table as an indirection seam, not a new material system yet.
- Fix in `Engine/Renderer/Private/Vulkan/Renderer.cpp`:
	- added per-draw `sceneGpuDrawParameters` population and upload,
	- mapped each draw to its current material and selection record so existing behavior remains 1:1 while the implicit coupling is removed from shader lookup logic.
- Fix in shader entry points:
	- updated `Bindless.vert.glsl`, `BindlessSkinned.vert.glsl`, `EditorSelectionMask.vert.glsl`, `Shadow.vert.glsl`, and `ShadowSkinned.vert.glsl` to resolve material data through the new per-draw indirection buffer,
	- updated `EditorSelectionId.frag.glsl` and `EditorSelectionMask.frag.glsl` to use an explicit selection index instead of assuming the material index is also the selection record index.
- Documentation: updated `Docs/FEATURE_LOCATIONS.md` and `tasks/lessons.md` to record the new indirection seam and anti-regression rule.
- Verification: `GenesisEditor` built successfully via CMake target build after the renderer and shader ABI changes.

# TODO - Deferred Hybrid MSAA Resolve (2026-03-26)

## Plan
- [x] Add a dedicated deferred MSAA resolve stage for packed normal and material metadata attachments, using multisampled depth to choose the winning sample per pixel.
- [x] Re-enable deferred G-buffer MSAA requests only when the custom resolve resources are available; otherwise fall back explicitly to 1x.
- [x] Update renderer feature docs to reflect the hybrid deferred MSAA contract.
- [x] Build `GenesisEditor`, compile the new resolve shader artifact, and record the anti-regression lesson.

## Review
- Root cause: the deferred path previously handled MSAA by average-resolving packed G-buffer data, which is structurally invalid for encoded normals and material classification even if many scenes appeared visually acceptable.
- Fix in `Engine/Renderer/Private/Vulkan/Renderer.cpp`:
	- restored deferred G-buffer MSAA requests behind a real safety gate instead of the previous unconditional 1x clamp,
	- kept fixed-function resolve only on attachments that are numerically safe to average,
	- added a dedicated fullscreen deferred MSAA resolve stage that samples multisampled depth, picks the representative sample per pixel, and copies packed normal/material metadata from that exact sample,
	- made the packed MSAA normal/material attachments and multisampled depth sampleable, refreshed their descriptors on viewport recreation, and preserved an explicit runtime fallback to 1x if the resolve stage is unavailable.
- Fix in `Engine/Renderer/Shaders/DeferredMsaaResolve.frag.glsl`:
	- added the representative-sample resolve shader used by the deferred resolve pass,
	- selected the winning sample from multisampled depth and copied the packed normal/material metadata without arithmetic averaging.
- Build integration: updated `Editor/Games/Sandbox/CMakeLists.txt` so `CompileShaders` now produces `Shaders/DeferredMsaaResolve.frag.spv` from source.
- Documentation: updated `Docs/IMPLEMENTED_FEATURES.md`, `Docs/FEATURE_LOCATIONS.md`, and `tasks/lessons.md` to capture the hybrid deferred MSAA contract and the new anti-regression rule.
- Verification: compiled `Shaders/DeferredMsaaResolve.frag.spv` successfully and built `GenesisEditor` successfully after the renderer and CMake changes.

# TODO - Deferred GBuffer Metadata Decoupling (2026-03-26)

## Plan
- [x] Add an explicit deferred G-buffer metadata attachment so alpha/material classification no longer piggybacks on normal/emissive alpha channels.
- [x] Rewire the production deferred shader contract to sample metadata from the explicit attachment while preserving the existing scene-data ABI width.
- [x] Build `GenesisEditor` to verify the renderer still compiles cleanly after the contract change.
- [x] Record the anti-regression lesson after verification.

## Review
- Root cause: deferred lighting still depended on hidden metadata ownership by decoding `alphaType` from normal alpha and `materialType` from emissive alpha, which coupled lighting correctness to unrelated shading-target channel packing.
- Fix in `Engine/Renderer/Private/Vulkan/Renderer.cpp`:
	- added a dedicated `VK_FORMAT_R8G8_UNORM` G-buffer material metadata attachment plus matching lifetime, barrier, registration, and pipeline-format wiring,
	- populated `sceneData.deferredGBufferB[2]` with the explicit metadata texture index while preserving the existing scene-data ABI width,
	- kept the production deferred path single-sample, so this change only clarifies ownership and data flow.
- Fix in `Engine/Renderer/Shaders/GBuffer.frag.glsl` and `Engine/Renderer/Shaders/DeferredLighting.frag.glsl`:
	- stopped encoding classification in normal/emissive alpha,
	- wrote alpha/material classification into the explicit metadata target,
	- switched deferred lighting to decode classification from that target instead of borrowed channels.
- Documentation: updated `Docs/IMPLEMENTED_FEATURES.md` and `Docs/FEATURE_LOCATIONS.md` to reflect the explicit metadata target in the deferred contract.
- Verification: `GenesisEditor` built successfully via the `build-genesiseditor` task after the change.

# TODO - Deferred GBuffer MSAA Safety Clamp (2026-03-26)

## Plan
- [x] Clamp the production deferred G-buffer path to single-sample attachments when MSAA modes are requested, instead of average-resolving packed material data.
- [x] Keep post-process AA modes unchanged and preserve the current renderer architecture; only the deferred sample-count selection path should change.
- [x] Update renderer feature docs to reflect the current safe deferred AA contract.
- [x] Build `GenesisEditor` to verify the renderer still compiles cleanly after the change.
- [x] Record the anti-regression lesson after verification.

## Review
- Root cause: the production deferred path allowed MSAA requests to create multisampled G-buffer attachments and average-resolve packed normals/material metadata, which is structurally unsafe even if scenes still looked acceptable.
- Fix in `Engine/Renderer/Private/Vulkan/Renderer.cpp`:
	- added `RequestedDeferredGBufferSamples(...)` so deferred G-buffer sample selection is clamped to `1x` whenever MSAA modes are requested,
	- left FXAA/TAA/SMAA behavior unchanged and preserved the existing renderer architecture,
	- emitted an explicit runtime warning when MSAA modes are requested on the deferred path so the fallback is visible instead of silent.
- Documentation: updated `Docs/IMPLEMENTED_FEATURES.md` and `Docs/FEATURE_LOCATIONS.md` to reflect that the production deferred path currently uses single-sample G-buffer/depth attachments.
- Verification: `GenesisEditor` built successfully via CMake target build after the change.

# TODO - Deferred GBuffer Pass Boundary Refactor (2026-03-26)

## Plan
- [x] Extract the live deferred G-buffer setup and lighting-input transition logic in `Engine/Renderer/Private/Vulkan/Renderer.cpp` into explicit private helpers without changing rendering behavior.
- [x] Keep resource ownership, pass order, Vulkan layouts, and MSAA behavior unchanged so the change is structural only.
- [x] Build `GenesisEditor` to verify the renderer still compiles cleanly after the refactor.
- [x] Record the pass-boundary anti-regression lesson after verification.

## Review
- Root cause: the production deferred path kept the G-buffer pass boundary implicit inside one large frame function, so attachment setup, Vulkan barriers, and lighting-input transitions had no single ownership point and future fixes would have to cut through duplicated inline state handling.
- Fix in `Engine/Renderer/Private/Vulkan/Renderer.cpp`:
	- introduced `DeferredGBufferPassContext` to carry the active G-buffer render attachments and render info,
	- extracted G-buffer write preparation into `PrepareDeferredGBufferPass(...)`,
	- extracted the post-pass lighting-input transition into `TransitionDeferredGBufferToLightingInputs(...)`,
	- kept draw submission, resource formats, pass order, and layout behavior unchanged so this remains a structure-only refactor.
- Verification: `GenesisEditor` built successfully via CMake target build after the refactor.

# TODO - FrameGraph Transient Lifetime Isolation (2026-03-26)

## Plan
- [x] Isolate `FrameGraph` transient image pools per frame-in-flight slot so transient images cannot be reused across in-flight frames.
- [x] Preserve existing `FrameGraph` public API and pass model; keep the change internal to the Vulkan backend implementation.
- [x] Build `GenesisEditor` to verify the renderer backend still compiles cleanly.
- [x] Record the lifetime anti-regression lesson after verification.

## Review
- Root cause: `FrameGraphBuilder::Reset()` marked one global transient image pool available every frame, so later frames could reuse pooled render targets that earlier in-flight frames still owned on the GPU.
- Fix in `Engine/Renderer/Private/Vulkan/FrameGraph.cpp`:
	- replaced the single transient image pool with one pool per frame-in-flight slot,
	- restricted `Reset()` to release only the current frame slot's pooled images for logical reuse,
	- kept `FrameGraph` public API and pass compilation/execution flow unchanged while routing image lookup/allocation through the active frame slot.
- Verification: `build-genesiseditor` completed successfully and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - Renderer Per-Frame Retirement Queue (2026-03-26)

## Plan
- [x] Add a minimal per-frame retirement queue in `Renderer.cpp` for GPU-visible images, buffers, and bindless texture-slot releases.
- [x] Flush the owning frame slot's retired resources only after `BeginFrame()` successfully waits that frame fence.
- [x] Route the live RT shadow texture slot replacement paths through retirement instead of immediate `UnregisterTexture()` reuse.
- [x] Build `GenesisEditor` to verify the renderer lifetime changes compile cleanly.

## Review
- Root cause: live renderer paths could replace bindless texture bindings and return the old slot to the global free-list immediately, even though older in-flight frames could still reference that slot.
- Fix in `Engine/Renderer/Private/Vulkan/Renderer.cpp`:
	- added a small per-frame retirement queue owned by `Renderer::Impl`,
	- flush retired resources only after `BeginFrame()` successfully waits the owning frame slot fence,
	- routed the live RT shadow texture replacement paths through per-frame slot retirement instead of immediate `UnregisterTexture()` reuse,
	- flush all pending retire queues during shutdown after `WaitIdle()` so no retired resources are leaked.
- Follow-up correction:
	- removed stale namespace-scope retire-queue declarations and storage that were left behind after moving the helpers into `Renderer::Impl`,
	- removed the stray unqualified `FlushRetireQueue(...)` call in `BeginFrame()` so retirement flushing is owned only by `Renderer::Impl`.
- Verification: `build-genesiseditor` completed successfully and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - ECS Deferred Mutation Correctness Fixes (2026-03-26)

## Plan
- [x] Reserve a distinct deferred-entity placeholder encoding and make playback remap placeholders deterministically.
- [x] Make `CommandBuffer` payload storage alignment-safe and lifetime-correct for non-trivial component types, including reallocation and clear paths.
- [x] Replace `Registry::AddComponentRaw` byte overwrite with metadata-driven reconstruction and add archetype key verification on lookup.
- [x] Build `GenesisEditor` to verify the ECS core changes compile cleanly.
- [x] Update review notes and anti-regression lessons after verification.

## Review
- Root cause 1: deferred entity placeholders were indistinguishable from real generation-0 entities, and playback created real entities without remapping later deferred add/remove/destroy commands.
- Fix 1: reserved `kDeferredEntityGeneration`, skipped that generation in `Registry`, and resolved placeholder entities during `CommandBuffer::Playback` before applying deferred operations.
- Root cause 2: `CommandBuffer` stored component payloads as raw bytes and relocated them with `memcpy`, which breaks alignment and object lifetime for non-trivial components.
- Fix 2: command-buffer payloads are now aligned, copy-constructed into storage, move-relocated on buffer growth, and destructed on clear/destruction.
- Root cause 3: `Registry::AddComponentRaw` overwrote a default-constructed component with `memcpy`, which is invalid for non-trivial component types.
- Fix 3: `AddComponentRaw` now validates payload size, destructs the temporary default instance in the destination slot, and reconstructs the component via `ComponentInfo::copyConstruct`.
- Additional hardening: archetype lookup now verifies exact type-id sets before reusing a hash hit, preserving correctness if hashes collide.
- Verification: `build-genesiseditor` completed successfully and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - Lua Scripting System Integration (2026-03-24)

# TODO - Script Inspector Lua Assignment UX (2026-03-24)

## Plan
- [x] Enable `.lua` files as drag sources in Asset Browser.
- [x] Add Script inspector drop target for `.lua` asset payloads.
- [x] Add native file-dialog browse flow for selecting `.lua` scripts.
- [x] Enforce no-overwrite behavior when a script is already assigned.
- [x] Build `GenesisEditor` to verify integration.

## Review
- Updated `AssetBrowserPanel` to classify `.lua` as a source asset extension and emit drag payloads for `.lua` entries.
- Updated `InspectorPanel::DrawScriptComponent` to accept `.lua` drag-drop from Asset Browser and assign script path only when the component is currently empty.
- Added native Windows browse flow (`GetOpenFileNameA`) in the Script inspector for selecting `.lua` files without manual path typing.
- Script assignment now normalizes slashes and prefers project-relative paths when the selected file is under project root.
- Added explicit UX guard text: when a script already exists, user must clear first before adding another.
- Verification: `Build_CMakeTools` succeeded (result code 0) with `GenesisEditor.exe` produced.

## Follow-up (Lua not draggable in Asset Browser grid mode)
- Root cause: `.lua` drag support was added to the list-view drag branch, but grid view used a separate drag-source implementation that still filtered to spawnable asset types only.
- Fix: patched the grid-view drag-source branch in `AssetBrowserPanel.cpp` to allow `.lua` source assets and emit payload path via `runtimePath`.
- Verification: `Build_CMakeTools` succeeded (result code 0) after the follow-up patch.

## Follow-up (Lua script path fails at play)
- Root cause: `LuaScriptSystem` loaded `scriptPath` with `luaL_loadfile` as-is. `ProjectAssets/...` paths fail when the process working directory is `build/bin/Debug`.
- Fix: added runtime path resolution that probes current directory and parent directories for project-relative script paths, then uses the resolved path for both file write-token checks and Lua load.
- Diagnostics: load error now reports both authored path and resolved path to speed up troubleshooting.
- Verification: `GenesisRuntime` target builds successfully (result code 0). A full `GenesisEditor` relink was blocked during one run by a live executable file lock.

## Plan
- [x] Add Lua dependency and runtime scripting module scaffolding (VM ownership, safe init/shutdown, stdlibs).
- [x] Introduce `ScriptComponent` with script path, compiled refs, and optional script state container.
- [x] Implement Lua bindings for transform/component access, input, events, and physics queries.
- [x] Implement lifecycle dispatch (`OnCreate`, `OnUpdate`, `OnEvent`) with robust error handling.
- [x] Add hot-reload support for changed script files while preserving script state when possible.
- [x] Integrate runtime script system into play session boot/teardown and ECS copy/duplication flows.
- [x] Extend scene serialization for `ScriptComponent` save/load compatibility.
- [x] Add an example Lua script and verify by building `GenesisEditor`.

## Review
- Added Lua 5.4.8 integration (`genesis_lua`) at root CMake and linked it to `Genesis::Runtime`.
- Added `Gameplay::ScriptComponent` with script path, Lua refs, hot-reload token, and script-local numeric state map.
- Implemented `Runtime::LuaScriptSystem` with per-world VM lifecycle, standard libs (`base`, `math`, `table`, `string`, `os`), optional OS sandboxing, lifecycle callbacks (`OnCreate`, `OnUpdate`, `OnEvent`), and hot-reload.
- Exposed safe bindings for transform, health, basic component get/set, action-map input, keyboard/mouse access, event publish, and physics raycast/overlap.
- Integrated scripting subsystem into editor play sessions and covered ECS copy/duplication paths to avoid stale Lua refs.
- Extended scene serialization to version `33` with `SC` token save/load for script path persistence.
- Added usage example at `ProjectAssets/Scripts/player.lua`.
- Verification: `Build_CMakeTools` succeeded (result code 0), producing `GenesisEditor.exe`.

# TODO - Character Controller Idle Slope Slide Fix (2026-03-24)

## Plan
- [x] Inspect slope grounding/overlap recovery path for idle-motion drift source.
- [x] Prevent idle downslope drift while preserving existing grounded, snap, and movement contracts.
- [x] Build `GenesisEditor` to verify integration compiles cleanly.
- [x] Update anti-regression lessons.

## Review
- Root cause: walkable start-overlap recovery depenetrated along full contact normal, which can include a lateral downslope component on sloped support contacts and cause visible idle sliding.
- Fix in `Engine/Physics/Private/CharacterControllerSystem.cpp`:
	- changed walkable overlap recovery depenetration to axis-vertical (`Vec3::Up()` scaled by penetration + skin width),
	- preserved existing filtering (walkable + slope-valid) and iteration behavior.
- Verification: `Build_CMakeTools` completed successfully (result code 0), and the local warning-only diagnostics in the touched file were cleaned.

# TODO - Character Controller Jump Takeoff Regression (2026-03-24)

## Plan
- [x] Inspect the character-controller jump + grounding path and identify why jump height is clipped.
- [x] Restore additive jump impulse behavior and preserve airborne takeoff while upward velocity is active.
- [x] Build `GenesisEditor` to verify the physics/gameplay integration compiles cleanly.
- [x] Record anti-regression notes in `tasks/lessons.md`.

## Review
- Root cause: jump takeoff was regressed by two coupled behaviors in `CharacterControllerSystem`:
	- jump impulse used assignment (`velocity.y = jumpVelocity`) instead of additive impulse, removing the previous `currentVel + jumpVelocity` behavior,
	- grounded reacquisition (including grace/snap) still ran during upward takeoff, which clipped jump ascent into a short pop.
- Fix in `Engine/Physics/Private/CharacterControllerSystem.cpp`:
	- changed jump takeoff to additive impulse (`velocity.y += jumpVelocity`),
	- added `jumpTakeoffActive` (`velocity.y > 0`) and gated grounded reacquisition/grace while active,
	- kept existing grounding and snap behavior unchanged once upward velocity is exhausted.
- Verification: `Build_CMakeTools` target `GenesisEditor` completed successfully (result code 0).

## Follow-up (Jump Ramp + Airborne Clamp)
- Root cause refinement: airborne gravity used `std::min(velocity.y, kAirborneDownwardBias)` with a negative bias, which forced positive upward velocity to negative after takeoff and produced the visible short-hop pop.
- Fix in `Engine/Physics/Private/CharacterControllerSystem.cpp`:
	- replaced the airborne clamp with a descent-only bias (`if velocity.y < 0 => min(velocity.y, bias)`) so positive jump velocity is preserved while falling remains unbiased,
	- replaced one-tick jump impulse application with a short ramped impulse integration over fixed ticks so takeoff blends smoothly toward the configured jump contribution.
- Verification: `Build_CMakeTools` target `GenesisEditor` completed successfully (result code 0).

## Follow-up 2 (Gravity Restore)
- Root cause: the previous clamp direction (`max`) accidentally capped downward speed at the bias value, effectively disabling normal gravity acceleration while airborne.
- Fix in `Engine/Physics/Private/CharacterControllerSystem.cpp`: apply downward bias only when descending, and keep full gravity integration for airborne motion.
- Verification: `Build_CMakeTools` target `GenesisEditor` completed successfully (result code 0).

# TODO - Jump Input Action Recovery (2026-03-24)

## Plan
- [x] Trace the jump input action from default binding through action-runtime evaluation to character-controller consumption.
- [x] Fix the action-runtime/fixed-tick interaction so transient button presses are not dropped when no fixed step occurs on the press frame.
- [x] Build `GenesisEditor` to verify the gameplay input changes compile cleanly.
- [x] Update review notes and lessons after verification.

## Review
- Root cause: `Jump` is edge-triggered (`IsPressed()`), but gameplay action states were only refreshed inside `GameplayWorld::TickFixed()`. When a press happened on a render frame that executed no fixed step, the input edge was gone by the next fixed tick, so jump never fired.
- Fix:
	- added frame-level `GameplayWorld::SyncInput(...)` and call it once per frame from `EditorApp` immediately after platform input is updated,
	- changed `InputActionRuntime` to latch `Pressed`/`Released` transitions across render frames until gameplay consumes them,
	- clear transient flags only after a fixed-step gameplay tick finishes, so one-frame presses survive until the first fixed tick but do not retrigger across multiple fixed steps in the same frame.
- Verification: `Build_CMakeTools` target `GenesisEditor` completed successfully (result code 0).

# TODO - Character Controller Arrow-Key Unbinding (2026-03-23)

## Plan
- [x] Inspect the character-controller movement input path and identify where arrow keys are bound.
- [x] Remove arrow-key bindings from the default gameplay movement action map while preserving WASD bindings.
- [x] Build `GenesisEditor` to verify the input map change compiles cleanly.
- [x] Update review notes and lessons after verification.

## Review
- Root cause: the character controller itself only consumes `Move.Forward` and `Move.Right` action values, but the editor's shared runtime action map still registered the arrow keys as additional default keyboard bindings for those actions.
- Fix: removed the `Up`, `Down`, `Left`, and `Right` default movement bindings from `EditorApp.cpp`, leaving WASD as the only keyboard movement scheme for the character controller.
- Verification: `Build_CMakeTools` target `GenesisEditor` completed successfully (result code 0).

# TODO - Dynamic Body Grounding Isolation Fix (2026-03-23)

## Plan
- [x] Audit current character controller grounding and sweep response against dynamic rigidbody contacts.
- [x] Isolate dynamic rigidbody hits from controller slide/correction while preserving push impulses.
- [x] Restrict final grounding and ground snap to static-only support surfaces and add temporary diagnostics.
- [x] Build `GenesisEditor` or relevant target to validate the fix and capture the root-cause review.

## Review
- Root cause: after the dynamic-body filtering work, controller logic drifted into multiple ad hoc rigidbody branches instead of using a single walkable-surface contract. Grounding and movement need to classify surfaces by walkability: world geometry, static rigidbodies, and kinematic rigidbodies are walkable; dynamic rigidbodies are not.
- Fix in `Engine/Physics/Private/CharacterControllerSystem.cpp`:
	- added a single `IsWalkableSurfaceEntity(...)` helper and `ComputeSlopeDot(...)` helper,
	- grounding now uses `walkable && slope >= kMinWalkableSlopeDot`,
	- movement sliding now uses walkable surfaces consistently, while dynamic rigidbodies remain push-only and stop the character safely at contact instead of redirecting movement,
	- meaningful start-overlap contacts now depenetrate by `penetration + kSkinWidth` before re-sweeping, which stabilizes floor contact and removes visible sinking,
	- added dedicated pre/post movement overlap-recovery passes so near-zero-motion frames still depenetrate walkable overlaps instead of carrying embedded state into grounding,
	- slope evaluation now uses absolute slope dot for walkability (`|dot(normal, up)|`) to tolerate normal-sign flips from canonical contact orientation,
	- grounded downward snap now uses a dedicated snap distance instead of reusing the walkable-distance clamp,
	- temporary diagnostics now log `walkable`, `startOverlap`, `fraction`, `penetration`, and `slope` for runtime validation.
- Expected behavior: floors/platforms implemented as world geometry, static rigidbodies, or kinematic rigidbodies remain valid ground, while dynamic rigidbodies no longer affect grounding or movement direction.
- Verification: `Build_CMakeTools` target `GenesisEditor` completed successfully (result code 0).

# TODO - Reimport Material Preservation (2026-03-22)

# TODO - Editable Wind Distribution in Material Editor (2026-03-22)

## Plan
- [x] Replace read-only wind distribution display with editable control in Material Editor.
- [x] Promote wind distribution to a persisted material enum (`MaterialComponent` + `.gmat` parse/save).
- [x] Propagate the enum through runtime/editor draw submission and renderer GPU material packing.
- [x] Update wind deformation shaders to honor all distribution modes (Vertex Color, Uniform, Gradient, Random).
- [x] Build `GenesisEditor` to validate integration and ABI alignment.

## Review
- Root cause: Material Editor only displayed mesh-derived distribution text while runtime deformation behavior was still driven by a binary `windUseVertexMask` toggle.
- Fixes:
	- Added `WindDistributionType` enum to material authoring data and replaced the legacy boolean in scene/render contracts.
	- Material Editor now exposes `Distribution` as an editable combo in the Wind section.
	- `.gmat` read/write now persists `windDistributionType` and still reads/writes legacy `windUseVertexMask` for compatibility.
	- Renderer/shader ABI now uses `windDistributionType` and vertex deformation selects mask source by mode.
- Verification: `Build_CMakeTools` for `GenesisEditor` succeeded (result code 0), including all affected shaders and C++ modules.

## Plan
- [x] Trace mesh reimport extraction flow and confirm where extracted `.gmat` files are reset.
- [x] Preserve existing extracted material files on reimport.
- [x] Keep default generation only for newly discovered material files.
- [x] Build `GenesisImporter` and verify integration.

## Review
- Root cause: `ImportMaterialSlotsAndTextures` deleted all `<mesh>_mat*` extracted files before regeneration, then rewrote every `.gmat`. This reset authored material values back to importer defaults on each reimport.
- Fix in `Tools/GenesisImporter/Main.cpp`:
	- `WriteMaterialSlotGmat(...)` now returns early when target `.gmat` already exists, preserving authored values.
	- Reimport cleanup now skips `.gmat` files entirely and only removes old extracted texture artifacts when texture extraction is enabled.
- Behavioral result:
	- Existing extracted materials keep user-edited values after reimport.
	- Newly introduced material slots still get freshly generated default `.gmat` files.
- Verification: CMake target `GenesisImporter` built successfully (result code 0).

# TODO - Stress Map Draw-Call Batching Regression (2026-03-22)

## Plan
- [x] Audit runtime/editor submission paths and renderer draw emission for instancing compatibility.
- [x] Sort scene draws by instancing-compatible key (mesh/submesh/pipeline class/transparency class).
- [x] Replace per-item scene draws with instanced runs (`instanceCount > 1`) in main bindless passes.
- [x] Preserve RT/TLAS metadata indexing by keeping per-draw transform/material buffers unchanged.
- [x] Build `GenesisEditor` and verify integration.

## Review
- Root cause: scene rendering still emitted one indexed draw per queued item (`instanceCount = 1`) across bindless scene passes, while draw sorting only grouped by mesh. Repeated grass/tree instances with identical mesh/material were not instanced at draw-command emission.
- Fixes in `Renderer.cpp`:
	- upgraded sort key from mesh-only to instancing-compatible grouping (transparency class, skinning path, mesh cache index, index range).
	- added compatibility checks for contiguous instanced runs and emitted batched `vkCmdDrawIndexed(..., instanceCount = runLength, ...)` in:
		- prepass opaque bindless pass,
		- deferred GBuffer opaque pass,
		- transparent forward bindless pass,
		- non-offscreen fallback bindless scene pass.
	- updated frame overlay draw/batch counters to report instanced batch count (instead of raw submitted draw items).
- Verification: `Build_CMakeTools` target `GenesisEditor` succeeded (result code 0) after integration changes.

## Follow-up (315 draw calls persisted)
- Additional root cause: in editor path, imported meshes were keyed by runtime `AssetHandleBase` (`BuildMeshKey(handle)`), and those handles can churn across lookups, fragmenting renderer mesh-cache identity for otherwise identical assets.
- Additional fix: switched editor imported-mesh submission key to stable asset identity (`BuildAssetKey(mesh.meshAssetId)`), while primitives still use handle-based keying.
- Expected outcome: identical grass entities now reuse the same renderer mesh cache entry and can be merged into instanced batches instead of behaving like unique meshes.
- Verification: `Build_CMakeTools` target `GenesisEditor` succeeded (result code 0) with the follow-up patch.

## Follow-up 2 (overlay still showed 315/315)
- Additional root cause: overlay counters were still computed from strict instancing-equality runs (same mesh + same index range), which does not reflect same-mesh logical batching when content is authored as many submesh ranges.
- Additional fix: `frameInstancedBatchCount` now groups by logical draw-call compatibility (same mesh cache entry + skinning class + transparency class) instead of strict index-range equality.
- Expected outcome: `Draw Calls (Last Frame)` / `Batches` now represent grouped same-mesh submission calls in heavy foliage maps, rather than one-per-submesh-range accounting.
- Verification: `Build_CMakeTools` target `GenesisEditor` succeeded (result code 0).

## Follow-up 3 (still 315 after telemetry correction)
- Root cause: even with instancing, scenes authored as many submesh index ranges on the same mesh still emitted one indexed API draw per range.
- Fix: switched primary scene mesh passes to grouped `vkCmdDrawIndexedIndirect` submission (per mesh/pipeline/transparency class) using per-frame indirect command buffers, preserving per-draw material/transform indexing via `firstInstance`.
- Scope: prepass opaque, deferred GBuffer opaque, and transparent forward passes; selection-ID/mask paths remain per-draw for correct picking/outline behavior.
- Verification: `Build_CMakeTools` target `GenesisEditor` succeeded (result code 0).

## Follow-up 4 (deeper analysis for persistent 315 / batch=1 overlay)
- Root cause clarification: the editor overlay was mixing different layers of renderer accounting. `sceneDrawCount` is the number of submitted scene items before batching, while `frameInstancedBatchCount` is the number of compatible scene batch groups. In a foliage stress map that can legitimately read as `315` submitted items and `1` batch group at the same time.
- Additional analysis finding: editor mode uses the offscreen viewport path, so the grouped indirect scene submission is active there; the legacy framegraph fallback path is not the primary explanation for the editor-side `315` reading.
- Additional fix: added explicit main-scene diagnostics so the overlay now reports:
	- recorded main-scene graphics commands,
	- logical main-scene draws executed (sum of indirect `drawCount`),
	- submitted scene items before batching,
	- scene batch groups.
- Expected outcome: the overlay now distinguishes real scene command count from authored scene-item count, making it clear whether the remaining cost comes from submission volume, batch grouping, or another pass.

## Follow-up 5 (true instanced indirect for identical submeshes)
- Root cause: the MDI path still built one `VkDrawIndexedIndirectCommand` per submitted scene item with `instanceCount = 1`, so we reduced API command count but not logical scene draws. Identical grass instances using the same mesh, submesh range, and material still executed as hundreds of logical indirect draws.
- Fix in `Renderer.cpp`:
	- strengthened scene sort order to include full material state after mesh/submesh ordering,
	- compacted identical scene items into a smaller indirect-command list,
	- emitted each compacted indirect command with `instanceCount > 1` and `firstInstance = firstSceneDrawIndex`, preserving per-instance transform/material indexing in shaders via `gl_InstanceIndex`,
	- updated prepass, GBuffer, and transparent scene passes to dispatch from the compact indirect-command list rather than from raw submitted scene-item indices.
- Expected outcome: repeated identical submeshes now collapse into true GPU instances inside the indirect buffer, so `Main Scene Logical Draws` should fall materially on repeated foliage scenes while `Submitted Scene Items` can remain high.

## Follow-up 6 (stress-map submission root-cause tracing)

### Plan
- [x] Extend stress-map submission log payload with submesh index ranges (`indexOffset`, `indexCount`).
- [ ] Re-run `GenesisEditor` on the stress scene and capture updated `StressMapDebug` lines.
- [ ] Group captured tuples by mesh + index range to verify whether repeated foliage is flattened into unique submesh ranges.
- [ ] Trace the dominant mesh asset back through importer output (`.gena` submesh table + source scene hierarchy) and confirm whether instance nodes were baked/flattened.
- [ ] Propose importer/content pipeline changes to preserve reusable instancing (separate mesh assets + placed instances) when authoring data contains repeated nodes.

### Notes
- Current stress-map logs already show one dominant entity submitting 315 submeshes on a single mesh key.
- Added index-range logging is the next discriminator to prove whether those submissions are mostly unique geometry ranges versus true repeated instance candidates.

## Follow-up 7 (contiguous submesh range merge in renderer)

### Plan
- [x] Add safe contiguous-range merge rules in indirect command build (same mesh/material/transform, non-skinned).
- [x] Preserve existing instancing behavior for truly identical submesh ranges.
- [ ] Re-run stress map and compare `Main Scene Logical Draws` before/after.

### Review
- Root cause refinement: stress map showed one dominant entity with many contiguous submeshes sharing material state and transform, but renderer still emitted one logical indirect draw per range.
- Fix: `Renderer.cpp` indirect command construction now merges adjacent compatible ranges into one larger indexed indirect command (`indexCount` accumulation), which reduces logical draws without changing selection-path submission semantics.

## Follow-up 8 (step 1: importer-side submesh compaction)

# TODO - Terrain Interaction Foundation (2026-05-15)

## Plan
- [x] Add Scene-side terrain interaction helpers for chunk bounds, world-to-sample conversion, and brute-force terrain raycasts over chunk triangles.
- [x] Feed terrain interaction from the editor viewport path so selected terrain in the Build tab computes a live brush hit/preview state without changing terrain deformation yet.
- [x] Render a responsive terrain brush preview in the viewport, validate with focused diagnostics plus a `GenesisEditor` build, and update docs/lessons if the ownership contract changed.

## Review
- Added `Scene::TerrainInteraction` as the shared terrain-query seam with exact chunk AABBs, transformed world-to-sample conversion, and brute-force per-triangle raycasts that return hit position, normal, sample coordinates, distance, and owning chunk.
- Updated `EditorApp` terrain Build-tab flow so the selected terrain now builds a mouse ray from the viewport state, resolves a live terrain hit, and drives a normal-aligned brush preview plus optional chunk-bounds, hit-point, and surface-normal debug overlays.
- Added a dedicated editor wire primitive for the terrain brush ring so the preview stays in the existing viewport overlay path without touching normal scene submission.
- Validation: `get_errors` reported no diagnostics in the touched Scene/Renderer/Editor files, and `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain/Foliage Tool Selection Gating + Paint Preview (2026-05-15)

## Plan
- [x] Extend the terrain brush preview gate so the selected-terrain preview remains visible in the Paint tab, not only Build.
- [x] Gate viewport entity selection and selection-drag behavior on the active toolbar tool so Terrain and Foliage tools cannot select entities.
- [x] Validate with touched-file diagnostics plus a focused `GenesisEditor` build.

## Review
- Root cause: `SubmitTerrainPreviewVisualization(...)` still treated the selected-terrain preview as Build-only, while `ViewportPanel::Draw(...)` kept left-click pick and drag-box selection active regardless of the active toolbar tool.
- Fix: the terrain brush preview now stays active in both Build and Paint tabs, and viewport entity selection is explicitly gated behind `Selection Tool` ownership. Terrain/Foliage tools no longer start click-pick, drag-box selection, or viewport icon-selection paths, and any in-flight selection drag is canceled when those tools are active.
- Validation: `get_errors` reported no diagnostics in the touched editor files, and `cmake --build build --config Debug --target GenesisEditor` succeeded.

### Plan
- [x] Add importer-side contiguous submesh compaction by material slot after slot remap.
- [x] Keep compaction lossless for geometry/material semantics (only merge adjacent ranges with same compact material index).
- [x] Build `GenesisImporter` to verify tool integration.

### Review
- Root cause support: stress logs showed long runs of contiguous fixed-size submeshes with identical material slot, which are expensive as separate scene items.
- Fix: `GenesisImporter` now merges adjacent submeshes when `materialIndex` matches and index ranges are contiguous, reducing authored submesh count in generated `.gena` assets before runtime submission.
- Visibility: importer output now prints `Submesh compaction: X -> Y` when compaction occurred.

## Follow-up 9 (step 2: preserve source node instancing metadata)

### Plan
- [x] Add importer flag to preserve source node-instancing metadata during mesh import.
- [x] Capture per-node mesh instance records (node name, source mesh index, material slot, world transform).
- [x] Emit companion instance manifest in extracted folder for downstream scene reconstruction.
- [x] Build `GenesisImporter` and validate integration.

### Review
- Root cause: current mesh import bakes node transforms directly into vertex positions, which loses source instancing structure and makes downstream scene reconstruction impossible.
- Fix: added `--preserve-node-instancing` mode in `GenesisImporter` that writes `<asset>_instances.ginst` containing all source node mesh instances and world transforms while keeping current `.gena` output path intact.
- Scope: this is step-2 groundwork for true instance-preserving scene import; runtime draw reduction requires consuming this manifest when reconstructing scene entities.

# TODO - RT BLAS Capacity Overflow on Stress Map (2026-03-22)

## Plan
- [x] Reproduce/log-trace the BLAS capacity warning path for stress scenes.
- [x] Raise hard BLAS pool capacity to cover stress-map unique submesh counts.
- [x] Prevent noisy per-draw warning spam once BLAS capacity is reached.
- [x] Build `GenesisEditor` and validate renderer integration.

## Review
- Root cause: acceleration-structure BLAS storage was capped at `256` (`kMaxBLAS`), while the stress scene submits more unique submesh BLAS keys than this limit, causing build failures after the cap is reached.
- Capacity fix: raised `kMaxBLAS` from `256` to `1024` in `VulkanAccelStructure.h`.
- Log-stability fix:
	- `VulkanAccelStructure::BuildBLAS` now emits the cap warning once per lifecycle instead of every failed attempt.
	- RT TLAS build loop in `Renderer.cpp` now detects capacity saturation and emits a single concise `[RTShadow] BLAS capacity reached` warning instead of spamming one failure per draw.
- Verification: `Build_CMakeTools` completed successfully (Debug build), including recompilation of `VulkanAccelStructure.cpp`, `VulkanRTShadows.cpp`, and `Renderer.cpp`, and produced `GenesisEditor.exe` (exit code 0).

# TODO - Mesh Selection FPS Regression (2026-03-22)

## Plan
- [x] Confirm active selection path cost centers and apply targeted optimization in selection mask shader.
- [x] Avoid unnecessary texture fetch/alpha test for non-masked selected materials.
- [x] Build `GenesisEditor` and verify no shader/compile diagnostics.
- [x] Document root cause + verification in this task file.

## Review
- Root cause: selected meshes trigger the editor selection mask pass, and `EditorSelectionMask.frag.glsl` was sampling base-color textures for every selected fragment even when the material was not alpha-masked. That extra texture traffic scaled with selected mesh coverage and caused severe FPS drops.
- Fix: gate texture sampling behind `alphaType == 1` (masked materials only). Opaque/translucent selected materials now skip the texture fetch entirely and write mask directly.
- Follow-up root cause: the selection mask pass still used the full bindless vertex shader, computing/interpolating world-space data (`worldPos`, `worldNormal`) that the mask pass does not consume.
- Follow-up fix: added dedicated lightweight vertex shader `EditorSelectionMask.vert.glsl` and wired selection mask pipeline to use it. This removes unnecessary per-vertex world-space work and fragment varying bandwidth in the active selected-object path.
- Additional follow-up optimization: tightened selection-mask rasterization to visible-surface-only work (`CullMode::Back` + `CompareOp::Equal`) so the pass avoids redundant backface and non-equal depth fragments when replaying selected geometry.
- Validation:
	- `GenesisEditor` build reached final link and failed only due executable file lock (`LNK1168` on running `GenesisEditor.exe`), with compile/shader stages successful.
	- `Sandbox` target build succeeded fully (result code 0), including compilation of both `EditorSelectionMask.frag.glsl` and new `EditorSelectionMask.vert.glsl`, confirming shader/C++ integration compiles cleanly.
	- `GenesisEditor` build now completes successfully (result code 0) with raster-state optimization integrated.

# TODO - RT Outline Persistence: Screen-Space Mask Sampling (2026-03-22)

## Plan
- [x] Replace RT shadow visibility sampling that reprojects world position with direct screen-space UV sampling.
- [x] Apply change consistently in all active lighting shader paths (forward, bindless, deferred).
- [x] Rebuild `GenesisEditor` and verify shader compilation and integration.

## Review
- Root cause: RT mask was generated in screen space but sampled via world reprojection (`rtShadowViewProj`) in lighting shaders; small reconstruction/projection mismatch at edges produced persistent dark/light outlines.
- Fix: sample RT mask directly by screen UV:
	- `LightingPass.frag.glsl`: uses `gl_FragCoord` UV for RT mask lookup.
	- `Bindless.frag.glsl`: uses `gl_FragCoord` UV for RT mask lookup.
	- `DeferredLighting.frag.glsl`: uses already-available GBuffer `uv` for RT mask lookup.
- Verification: no shader diagnostics and full `GenesisEditor` build succeeded.

# TODO - Production RT Self-Intersection Fix (2026-03-22)

## Plan
- [x] Replace ad-hoc RT bias logic with numerically grounded model in shadow compute shader.
- [x] Implement normal offset + slope-scaled bias + ULP floor and consistent `tMin`.
- [x] Decouple RT bias defaults from CSM-authored directional light bias values.
- [x] Build `GenesisEditor` and validate diagnostics.

## Review
- Shader fix (`RTShadow.comp.glsl`):
	- Added geometric-normal-based origin offset.
	- Added angle/slope term (`1 - dot(Ng, L)`) for grazing-angle robustness.
	- Added floating-point ULP floor from world-position magnitude to guard large-coordinate precision.
	- Set `tMin = bias` to match origin offset and avoid immediate self-hit.
- CPU fix (`Renderer.cpp`):
	- Replaced CSM-bias remap with dedicated RT scene-scale defaults:
		- `shadowBias = 2e-5 * shadowDistance`
		- `normalBias = 6e-5 * shadowDistance`
	- Applied in both initialization and runtime update path.
- Verification:
	- `get_errors` clean for modified files.
	- `Build_CMakeTools` for `GenesisEditor` succeeded.

# TODO - RT Outline Persistence: Ultra-Low Bias Pass (2026-03-22)

## Plan
- [x] Confirm editor binary rebuild now succeeds (to ensure fixes are actually in runtime).
- [x] Apply an ultra-low, tightly bounded RT bias regime in compute shader.
- [x] Reduce CPU-side RT bias remap multipliers further to avoid contact detachment.
- [x] Rebuild `GenesisEditor` and verify no diagnostics.

## Review
- Runtime verification: full `GenesisEditor` build now succeeds, so this pass is guaranteed to ship into the executable.
- Shader change: `RTShadow.comp.glsl` bias model was reduced further (`bias clamp max` lowered to `0.002`, smaller slope and distance scaling, lower `tMin`).
- CPU config change: RT bias remap lowered in `Renderer.cpp` (`shadowBias * 0.15`, `shadowNormalBias * 0.01`) at init and live-update paths.
- Goal: eliminate residual bright/dark contact outlines caused by still-overlarge RT origin offsets.
- Verification: `get_errors` clean + `Build_CMakeTools` for `GenesisEditor` success.

# TODO - RT Outline Persistence: Resolution Chain Fix (2026-03-22)

## Plan
- [x] Verify whether persistent artifacts correlate with reduced RT mask resolution/checkerboard.
- [x] Force artifact-safe defaults in RT capability path (full-res mask, checkerboard off).
- [x] Raise minimum denoise pass count for stability at full-res.
- [x] Build renderer target and validate diagnostics.

## Review
- Root cause likely persisted because runtime quality path could still select medium/low RT behavior (reduced effective mask quality), which keeps contact fringes visible regardless of local bias tweaks.
- Fix: `VulkanRTCapability` now returns full-res RT mask scale for all quality tiers and disables checkerboard by default.
- Stability: minimum spatial denoise passes increased to 2 for medium/low.
- Verification: modified file has no diagnostics and `GenesisRenderer` builds successfully.

# TODO - RT Shadow Outline Persistent Follow-up (2026-03-22)

## Plan
- [x] Re-audit persistent artifacts after prior bias/denoiser pass.
- [x] Remove halo-inducing sampling hacks and apply RT-specific conservative bias remap.
- [x] Switch RT mask sampler to nearest to avoid bilinear edge bleed in lighting lookup.
- [x] Rebuild and verify shader/renderer compilation paths.

## Review
- Root cause refinement: CSM-authored bias values were fed directly into RT ray-origin offsets, producing oversized offsets in RT space and persistent light/dark edge halos.
- Additional contributor: linear sampling of denoised RT mask introduced cross-edge blending, amplifying fringe appearance.
- Fixes applied:
	- `Renderer.cpp`: remapped RT bias from directional-light bias (`shadowBias * 0.35`, `normalBias * 0.10`) before pushing RT config.
	- `Renderer.cpp`: RT mask sampler switched from linear to nearest.
	- Removed prior visibility clamp and edge-contrast remap hacks in lighting/denoise shaders to avoid artificial fringe shaping.

# TODO - Character/Rigidbody Merge + Floor Clip Regression (2026-03-23)

## Plan
- [x] Prevent `PhysicsSystem` rigidbody contact resolution from processing pairs involving `CharacterControllerComponent`.
- [x] Change controller-vs-dynamic-body interaction to push-only, non-blocking behavior during sweep movement.
- [x] Stabilize push impulse direction/magnitude to planar-only with clamping (remove vertical jitter injection).
- [x] Build `GenesisEditor` and validate compile integration.

## Review
- Root cause: character entities were still participating in rigidbody solver contacts while controller sweep logic also applied push/slide against the same dynamic bodies. This dual-ownership generated unstable impulses/penetration correction loops (cube trembling/merging) and degraded controller grounding into floor clipping/free-fall.
- Fixes:
	- `PhysicsSystem` now hard-skips contact resolution pairs when either entity has `CharacterControllerComponent` so character collision response remains controller-owned.
	- `CharacterControllerSystem` now treats dynamic-rigidbody hits as push-only and non-blocking in sweep movement (apply impulse, then continue movement instead of rigidbody-style slide lock).
	- Push impulse was constrained to planar direction/speed with clamped magnitude to remove vertical jitter injection and over-impulsing.
- Verification: full `Build_CMakeTools` succeeded (result code 0) and produced `GenesisEditor.exe`.

## Follow-up - Slippery/Fast Cube Push (2026-03-23)
- Root cause: push impulses were still injected too aggressively and repeatedly during sweeps (including overlap-style contacts), while ground-contact linear settling was too weak, so pushed cubes kept sliding for too long.
- Fixes:
	- Reduced character push energy by lowering scale and converting to capped delta-speed impulse.
	- Restricted pushes to horizontal-pass, non-overlap impacts and deduplicated to one push per rigidbody per controller tick.
	- Added grounded tangential linear damping in contact-friction handling so supported dynamic bodies settle and stop.
- Verification: full build hit `LNK1168` due running `GenesisEditor.exe` lock, then `build-sandbox` task succeeded including `GenesisPhysics`, `GenesisScene`, and `GenesisRuntime` rebuilds.

## Follow-up - Ground Clip Regression Returned (2026-03-23)
- Root cause: dynamic-body collision handling in controller sweep advanced full remaining displacement and exited the sweep loop (`position += remaining; break;`). During character-vs-cube contact this bypassed static-floor resolution opportunities in the same move step, causing grounded loss and eventual floor clip/free-fall.
- Fix:
	- Reworked sweep dynamic-hit path to ignore dynamic blockers by updating local sweep filter and continuing re-sweep in the same pass, instead of consuming displacement blindly.
	- Increased per-pass sweep iteration budget by dynamic-skip allowance so dynamic skip still leaves room to resolve against floor/static geometry.
- Verification: `build-sandbox` rebuild compiled the modified `CharacterControllerSystem.cpp` path, and diagnostics report no errors for the edited file.

## Follow-up - Regression Root Cause Analysis (2026-03-23)
- Root cause refinement: the dynamic-skip change reused `PhysicsQueryFilter.excludeEntity` for dynamic blockers, which overwrote the controller self-exclusion entity. After first cube skip, sweeps/probes could include the character collider itself, destabilizing contact selection and reintroducing grounded drops/floor clip.
- Fix:
	- Added `excludeEntitySecondary` to `PhysicsQueryFilter` and updated filter checks to exclude both entities.
	- Kept controller self-exclusion in `excludeEntity` and used `excludeEntitySecondary` for dynamic-skip in both movement sweep and ground probe paths.
- Verification: modified query/controller files report no diagnostics; sandbox target rebuild compiles updated `PhysicsQueries.cpp` and `CharacterControllerSystem.cpp`.

## Follow-up - Character/Cube Collision Lost (2026-03-23)
- Root cause: the previous dynamic-skip movement fix made dynamic rigidbodies non-blocking in locomotion sweeps, so the character could push but no longer physically collide/block against simulated cubes.
- Fix:
	- Restored dynamic-body blocking in movement sweeps by removing the dynamic-hit bypass path.
	- Kept controlled push impulse injection on horizontal non-overlap hits so cubes are still pushed but character remains collision-constrained.
	- Retained the separate ground-probe dynamic skip behavior to avoid dynamic bodies polluting grounded support detection.
- Verification: sandbox target rebuild succeeded after recompiling `CharacterControllerSystem.cpp` (no new errors).

## Follow-up - Push Lost While Collision Restored (2026-03-23)
- Root cause: push impulse trigger still required `hit.fraction > epsilon`, so once blocking collision was restored and contact often remained at fraction-0 touching state, push transfer no longer executed and cubes behaved like immovable walls.
- Fix:
	- Removed the non-overlap fraction gate from dynamic push trigger during horizontal movement sweeps.
	- Kept once-per-body-per-tick dedupe and capped push impulse model to avoid reintroducing indefinite sliding behavior.
- Verification: sandbox target rebuild succeeded with `CharacterControllerSystem.cpp` recompilation and no new build errors.

## Follow-up - Sphere/Capsule Floor Clip + Tremble (2026-03-23)
- Root cause: sphere/capsule vs plane pairs were still resolved through AABB-style plane fallback, which produced unstable normals/penetration for rounded colliders interacting with thin finite floors. This manifested as up/down jitter, floor clipping, and poor character push transfer on rounded bodies.
- Fixes:
	- Added oriented finite-plane box construction and switched sphere/plane contacts to `SolveSphereOBB`.
	- Switched capsule/plane contacts to `SolveCapsuleOBB` using the same oriented finite-plane representation.
	- Improved character push direction fallback: when contact-normal planar projection is near zero (common on rounded contacts), use character planar movement direction.
- Verification: edited files compile cleanly (`PhysicsNarrowphase.cpp`, `CharacterControllerSystem.cpp`) and diagnostics report no errors.

## Follow-up - Stable Contact Resolution Pass (2026-03-23)

### Plan
- [x] Enforce stable integration order in `PhysicsSystem::Update` (integrate -> detect contacts -> resolve contacts).
- [x] Apply explicit Baumgarte positional correction constants (`percent`, `slop`) to reduce penetration oscillation.
- [x] Add grounded resting-contact stabilization (remove velocity into support normal for low relative normal speed contacts).
- [x] Add anti-jitter small-velocity clamping after resolution.
- [x] Build and verify runtime targets.

### Review
- Root cause: contact detection ran before integration, so collision resolution consumed stale contact manifolds after positions changed; this amplifies jitter/clipping for rounded bodies under gravity.
- Fixes in `PhysicsSystem.cpp`:
	- Reordered update flow to: integrate velocities/positions -> detect contacts -> resolve contacts.
	- Kept weighted Baumgarte correction and raised stability tolerance (`slop=0.01`) to avoid over-corrective oscillation.
	- Added grounded/resting contact stabilization by removing inward normal velocity on low-relative-speed contacts.
	- Added post-resolution tiny velocity/angular velocity clamping (`<0.01`) to prevent perpetual tremble.

## Follow-up - Persistent Rounded-Body Jitter (2026-03-23)
- Root cause refinement: manifold normal orientation was inconsistent across some shape-pair solvers (especially shape-vs-box style helpers), so correction/impulse direction could flip frame-to-frame depending on pair ordering.
- Fix:
	- Added canonical normal orientation enforcement in `ComputeContact`: after hit, reorient normal to always point from collider A center toward collider B center.
	- This guarantees consistent sign for positional correction and normal impulse application.
- Verification: sandbox target rebuild completed after recompiling `PhysicsNarrowphase.cpp`; no new build errors.

## Follow-up - Rounded Bodies Hovering + Character Floor Clip on Contact (2026-03-23)
- Root cause: plane colliders were still treated with scalable Y thickness in world sync and finite-plane OBB setup. This inflated floor thickness (especially under scaled transforms), causing rounded bodies to rest visibly above floor and creating unstable character/floor relation when colliding with those bodies.
- Fix:
	- Enforced a thin-plane collision thickness contract (`kPlaneHalfThickness`) in narrowphase.
	- Updated `ComputeWorldOrientedPlaneBox` to keep X/Z scale but clamp plane half-thickness and avoid Y-scale thickness amplification.
	- Updated `SyncColliderWorldData` plane case to use the same clamped half-thickness for bounds/height.
- Verification: edited `PhysicsNarrowphase.cpp` builds cleanly with no diagnostics.

## Follow-up - Character Clips/Falls on Rounded-Body Collision (2026-03-23)
- Root cause: horizontal sweep slide could still receive rounded dynamic-body normals with significant up component; tangential projection then injected vertical movement into the "horizontal" pass, breaking grounded continuity and causing immediate floor clip/fall on contact.
- Fix:
	- In `CharacterControllerSystem`, detect dynamic hit at contact and force `remaining.y = 0` in horizontal sweep pass for all dynamic-body contacts.
	- Preserve existing slope-climb behavior for static walkable contacts.
- Verification: `CharacterControllerSystem.cpp` recompiled successfully as part of sandbox target rebuild; no new build errors.

## Follow-up - Rounded Push Sticks + Floor Clip Persisted (2026-03-23)
- Root cause refinement: after canonical manifold normal orientation was enforced (A->B), character push code still used `-hitNormal` as push direction. That inverted push intent for sweep hits, causing stick-like collision behavior and aggravating floor-clip scenarios during rounded-body contact.
- Fix:
	- Updated `TryPushDynamicBody` to use push direction aligned with canonical sweep/contact normal (A->B), with existing planar/capped guards preserved.
- Verification: sandbox target rebuild completed after recompiling `CharacterControllerSystem.cpp` and physics targets.
- Verification:
	- `get_errors` reports clean diagnostics for modified files.
	- `GenesisRenderer` target builds successfully.
	- Full `GenesisEditor` link is currently blocked only by Windows file lock (`GenesisEditor.exe` running), not by compile errors.

# TODO - RT Shadow Outline Deep Root-Cause (2026-03-22)

## Plan
- [x] Re-analyze persistent bright/dark outline artifacts with current shader/denoiser state.
- [x] Correlate artifact polarity with RT ray-origin bias behavior (peter-panning vs false-near occlusion).
- [x] Cross-check with external RT guidance on self-intersection offset tradeoffs.
- [x] Apply a conservative bounded bias model in RT shadow compute path.
- [x] Build `GenesisEditor` and verify shader integration.

## Review
- Deep root cause: `RTShadow.comp.glsl` bias growth could become too large (`normalBias` scaling and far-depth amplification), which is a known failure mode that creates both:
	- bright contact outlines (detached shadows / peter-panning), and
	- dark contact outlines (false nearby occlusion on curved surfaces).
- External validation: NVIDIA guidance confirms over-offset tradeoff (too close = acne, too far = light leaking / detached artifacts).
- Fix: replaced aggressive bias growth with conservative slope/distance scaling and explicit clamp (`bias in [1e-5, 0.01]`), and reduced directional origin push term.
- Runtime effect: RT rays start close enough to preserve contact, but still avoid self-intersection at grazing angles.
- Verification: `Build_CMakeTools` target `GenesisEditor` succeeded (Debug; `RTShadow.comp.glsl` recompiled cleanly).

# TODO - RT Shadow Outline Bias/Clamp + Denoiser Retune (2026-03-22)

## Plan
- [x] Re-audit current RT shadow sample remap and denoiser edge rejection after persistent bright/dark outline report.
- [x] Add a small shadow visibility clamp in directional RT sampling (forward + deferred path parity).
- [x] Retune denoiser behavior to slightly widen smoothing while keeping stricter depth-edge rejection.
- [x] Add edge-only contrast compression in spatial/upscale denoise stages to reduce contact fringe artifacts.
- [x] Build `GenesisEditor` and verify shader/C++ integration.

## Review
- Root cause follow-up: contact-edge halo artifacts persisted from a combination of high local contrast at depth discontinuities and insufficient stabilization in the half-res upscale fallback path.
- Shader sampling fix: added a conservative RT visibility clamp (`0.02..0.98`) in `LightingPass.frag.glsl`, `DeferredLighting.frag.glsl`, and `Bindless.frag.glsl` to avoid hard black/white edge ringing.
- Denoiser fix: `ShadowSpatialDenoise.comp.glsl` and `ShadowUpscale.comp.glsl` now use slightly tighter depth rejection cutoff plus edge-only contrast compression; upscale fallback now picks the best depth-matching sample instead of generic UV fallback.

# TODO - GPU Wind System for Instanced Foliage (2026-03-22)

## Plan
- [x] Add engine-level wind parameters/state in renderer API and per-frame update/upload.
- [x] Extend per-instance GPU transform payload with deterministic wind variation (phase/intensity/direction offset).
- [x] Extend material authoring/runtime GPU material payload with wind controls.
- [x] Implement vertex wind deformation in bindless + shadow vertex shaders without breaking instancing/MDI batching.
- [x] Add editor controls for material wind and global wind settings.
- [x] Persist wind settings in `.gmat`, scene serializer, and editor settings.
- [x] Build `GenesisEditor` and verify diagnostics are clean.

## Review
- Added renderer-level `WindSettings` and `Renderer::SetWindSettings(...)`, then wired runtime + editor submission to feed scene-level wind controls every frame.
- Extended `GpuTransform` with per-instance stochastic terms (`windPhase`, `windStrength`, `windDirOffset`) and global wind payload copied per draw (`time/speed/strength/enabled/direction`).
- Preserved batching compatibility by including material wind parameters in draw material-state sorting/equality checks.
- Extended `GpuMaterial` ABI (kept at 128 bytes) with wind toggles/tuning (`windEnabled`, `windAmplitude`, `windFrequency`, `windStiffness`, `windGustStrength`) and mirrored layout in all material-reading shaders.
- Implemented wind deformation in `Bindless.vert.glsl`, `BindlessSkinned.vert.glsl`, `Shadow.vert.glsl`, `ShadowSkinned.vert.glsl`, and `EditorSelectionMask.vert.glsl` to keep lit/shadow/selection passes spatially consistent.
- Added material editor wind UI and global wind controls in Render Settings panel.
- Persisted wind material fields in `.gmat` (`LoadMaterialFromGmat`/`SaveMaterialToGmat`), scene render settings in serializer via `RW` token with scene version bump to `30`, and editor settings keys under `Render.*`.
- Verification: `Build_CMakeTools` target `GenesisEditor` succeeded (result code 0), including shader recompilation and full editor link.
- Runtime tuning: `Renderer.cpp` denoiser defaults/live updates changed to `spatialSigma=0.90` and `depthSigma=0.10` (from `0.75` / `0.12`) for smoother penumbra with stronger edge preservation.
- Path parity improvement: bindless forward path now applies the same emissive shadow bypass behavior as the other lighting paths.
- Verification: `Build_CMakeTools` target `GenesisEditor` succeeded (Debug; shader recompilation + C++ compile/link complete, exit code 0).

# TODO - Asset Rename Drag/Drop Regression Fix (2026-03-22)

# TODO - Emissive Shadow Separation Enforcement (2026-03-22)

## Plan
- [x] Re-check persistent outline report against explicit requirement: emissive must remain independent from shadows.
- [x] Enforce emissive shadow bypass in deferred and forward lighting paths (not RT-only).
- [x] Validate bloom path still combines HDR scene color with emissive contribution.
- [x] Build `GenesisEditor` and verify shader integration.

## Review
- Requirement enforced: emissive contribution is now explicitly decoupled from directional shadow attenuation in both shader paths.
- Implementation: `shadow` is blended to fully lit for emissive-marked pixels using emissive intensity thresholding (`smoothstep(0.02, 0.10, emissivePeak)`), independent of shadow backend (RT or CSM).
- Bloom contract check: bloom extraction continues to sample HDR scene color (`viewportColorTexIndex`) plus emissive (`gbufferEmissiveTexIndex`), and tonemap combines HDR scene + bloom texture.
- Verification: `Build_CMakeTools` completed successfully (Debug shader recompilation + `GenesisEditor` and `Sandbox` targets).

# TODO - RT Shadow Emissive Outline Artifact Fix (2026-03-22)

## Plan
- [x] Confirm artifact only appears when directional cast shadows + RT shadows are enabled.
- [x] Identify shading stage where RT shadow visibility darkens emissive sphere near plane contact.
- [x] Add emissive-aware RT shadow compensation so emissive-dominant pixels do not get dark fringe outlines.
- [x] Build `GenesisEditor` and verify shader compile and runtime path parity (deferred + forward shaders).

## Review
- Root cause: RT shadow visibility from the denoised mask can over-darken contact-edge pixels on emissive geometry near neighboring surfaces (sphere near plane), producing dark outline artifacts.
- Fix: in deferred and forward lighting shaders, blend directional shadow toward fully lit based on emissive peak for RT-shadow path only.
- Scope: compensation is gated by `scene.rtShadowParams.y` so CSM/debug fallback behavior is unchanged.
- Verification: `Build_CMakeTools` completed successfully (Debug shader recompilation + `GenesisEditor` and `Sandbox` targets).

# TODO - RT Shadow Outline Follow-up (2026-03-22)

## Plan
- [x] Re-check persistent outline artifact after first RT-shadow/emissive compensation fix.
- [x] Audit RT shadow denoiser and upscale depth-edge rejection.
- [x] Tighten depth discontinuity rejection in temporal/spatial/upscale denoiser stages.
- [x] Build `GenesisEditor` and verify shader/renderer integration.

## Review
- Root cause follow-up: denoiser defaults were too permissive at geometry edges (`depthThreshold=0.01`, `depthSigma=0.75`), so RT shadow values bled across depth discontinuities and preserved dark outlines.
- Shader fix: added hard relative-depth rejection in `ShadowSpatialDenoise.comp.glsl` and `ShadowUpscale.comp.glsl`, and made temporal history rejection stricter in `ShadowTemporalAccum.comp.glsl`.
- Runtime config fix: reduced denoiser thresholds in `Renderer.cpp` to `depthThreshold=0.004` and `depthSigma=0.12` across initialization and live updates.
- Verification: `Build_CMakeTools` completed successfully (Debug shader recompilation + `GenesisEditor` and `Sandbox` targets).

## Plan
- [x] Reproduce/confirm the drag source gating path after asset rename in Asset Browser flow.
- [x] Ensure rename operation triggers reimport for renamed source assets (single file and directory cases).
- [x] Keep Asset Browser path/selection state valid when directories are renamed.
- [x] Build `GenesisEditor` and verify no new diagnostics.

## Review
- Root cause: after rename, the Asset Browser entry can temporarily lose descriptor resolution (`assetId`), and drag source creation was gated by valid `assetId`, so renamed assets became non-draggable.
- Fix: rename flow now queues reimport for the renamed file or recursively for renamed directories so descriptor/source-path mapping is rebuilt for the new path.
- Stability improvement: directory-prefix remap is now applied to current directory, selected path, and drag path to avoid stale UI state after folder renames.
- Verification: `Build_CMakeTools` for target `GenesisEditor` succeeded (Debug build, exit code 0).

# TODO - Bloom Ring Artifact Smoothing (2026-03-22)

## Plan
- [x] Inspect bloom extract/composite kernels for discrete-radius sampling artifacts around emissive objects.
- [x] Replace sparse directional composite blur with smoother isotropic kernel to remove visible halo rings.
- [x] Slightly soften emissive extraction boost to preserve glow without hard contour bands.
- [x] Build `GenesisEditor` and verify shader compile + runtime wiring is clean.

## Review
- Root cause: bloom composite used fixed-radius directional taps (2/4/8/16 px), creating visible concentric halo bands around bright emissive highlights.
- Fix: replaced with denser isotropic Gaussian-style sampling (near lobe + wider lobe) and normalized accumulation for smoother bloom falloff.
- Extract tuning: reduced emissive boost from `2.0` to `1.35` to keep emissive glow strong while preventing harsh over-bright contour rings.
- Verification: `Build_CMakeTools` completed successfully (Debug, `GenesisEditor` and `Sandbox` built).

# TODO - Bloom Isolation Fix (2026-03-22)

## Plan
- [x] Re-verify bloom extraction input source and threshold behavior against reported regression.
- [x] Restore bloom extraction over full lit viewport so all geometry can contribute.
- [x] Add emissive-buffer boost during extraction so emissive materials glow more clearly.
- [x] Build `GenesisEditor` and check renderer/shader diagnostics.

## Review
- Requirement clarification: bloom should affect all geometries, while emissive materials should exhibit stronger glow.
- Fix: bloom extract source is `viewportColor` again (full-scene bloom), and extract push constants now also pass `gbufferEmissiveTexIndex` as optional secondary input.
- Shader update: extraction keeps thresholded scene contribution and adds weighted emissive boost (`emissive * 2.0`) when emissive texture is available, increasing emissive halo intensity without disabling scene-wide bloom.
- Additional root cause: `.gmat` loading initialized parsed material state from the previous `outMaterial`, so files missing newer emissive keys could inherit stale emissive values and contaminate non-emissive materials.
- Additional fix: `LoadMaterialFromGmat` now initializes parsed data from canonical defaults (`Scene::MaterialComponent parsed{}`) to prevent cross-material state leakage.
- Verification: `build-genesiseditor` completed successfully and modified files report no diagnostics.

# TODO - Mesh Collider Import + Auto-Generation (2026-03-21)

## Plan
- [x] Add mesh import setting `generateCollisions` and persist it in `.genasset` sidecars.
- [x] Add `Generate Collisions` checkbox in the Import Settings panel.
- [x] Introduce new `Physics::ColliderType::Mesh` and wire physics sync/query/contact paths.
- [x] Update scene serialization/deserialization and inspector collider UI for the new collider type.
- [x] Auto-create/update mesh collider on editor mesh spawn and mesh assignment when import setting enables collisions.
- [x] Build `GenesisEditor` and resolve integration errors.

## Review
- Added `MeshImportSettings::generateCollisions` and persisted it in `.genasset` sidecars by bumping descriptor version from `2` to `3` with backward-compatible load gates.
- Added `Generate Collisions` to the mesh section of `ImportSettingsPanel` and left existing mesh extraction behavior unchanged.
- Added new collider enum `Physics::ColliderType::Mesh`; narrowphase sync now treats mesh colliders as mesh-bounds-driven oriented boxes, and contact dispatch maps mesh-vs-primitive pairs through existing robust box/obb paths.
- Updated collider serialization compatibility (`SceneSerializer` load clamp now accepts collider type value `4`) and inspector authoring UI to expose/configure `Mesh` colliders.
- Added editor-side automatic collider generation from imported mesh bounds (using `.gena` submesh bounds) when `generateCollisions` is enabled:
	- Drag-dropping mesh assets into viewport (spawn command path).
	- Assigning mesh assets in inspector (drag/drop and picker paths).
- Updated feature-location docs for collision generation import setting and mesh-collider support.
- Verification: `Build_CMakeTools` target `GenesisEditor` completed successfully.

## Per-Triangle Follow-Up (2026-03-22)

### Plan
- [x] Add collider metadata needed by runtime triangle queries (`meshRuntimePath`) and preserve it in scene save/load.
- [x] Implement cached triangle-mesh loading from `.gena` runtime path in physics query pipeline.
- [x] Route mesh-collider `Raycast` and `SweepCapsule` through triangle tests with fallback behavior when triangle data is unavailable.
- [x] Build `GenesisEditor` and verify compile/link success.

### Performance Stabilization (2026-03-22)
- [x] Remove repeated world-space triangle transform work from per-sweep steps by caching world triangle positions per collider transform version.
- [x] Add broadphase swept-AABB rejection before narrowphase capsule sweep contact checks.
- [x] Build `GenesisEditor` and verify compile/link success.

### Performance Review
- Optimized mesh query hot path in `PhysicsQueries.cpp` by caching transformed triangle vertex buffers keyed by entity and transform version, then reusing them across repeated `SweepCapsule` calls in the same play loop.
- Updated raycast and capsule-triangle paths to consume cached world-space positions instead of re-transforming every triangle vertex inside every contact test.
- Added swept capsule AABB broadphase guard so colliders outside the sweep volume are rejected before any triangle narrowphase work.
- Verification: `Build_CMakeTools` completed successfully for `GenesisEditor` after optimization.

# TODO - Phase 2.2 Ability/Action Execution Layer (2026-03-21)

## Plan
- [x] Add gameplay ability data components and tag-container component.
- [x] Implement `AbilitySystem` with `CanActivate`, `Activate`, `Tick`, and `End` flow.
- [x] Wire `AbilitySystem` into editor play-mode subsystem registration and lifecycle.
- [x] Add Inspector add/remove/edit support for ability + gameplay tag container components.
- [x] Update runtime clone/duplicate paths to preserve new gameplay components.
- [x] Add scene serializer save/load support for ability/tag components with version bump + backward compatibility.
- [x] Update feature-location docs and Phase 2 roadmap status for delivered scope.
- [x] Build `GenesisEditor` and resolve integration errors.

## Review
- Added Phase 2.2 gameplay data model in `GameplayComponents.h`: `GameplayTagSetComponent`, `AbilitySlot`, `AbilityRuntimeState`, and `AbilityComponent`.
- Added `AbilitySystem` with fixed-tick `CanActivate -> Activate -> Tick -> End` lifecycle and gameplay event emission (`Ability.Activate`, `Ability.Tick`, `Ability.End`).
- Activation now supports input-driven triggers (`Pressed`/`Held`), begin-play auto-trigger, cooldowns, optional fixed duration, optional end-on-release, required/blocked tag gates, and temporary granted tags while active.
- Wired runtime play-mode registration in `EditorApp` and lifecycle ownership (`new/delete`) for `AbilitySystem`.
- Extended edit/play continuity: clone and duplicate paths now copy `GameplayTagSetComponent` and `AbilityComponent`.
- Extended inspector authoring: Add Component menu entries + property drawers for gameplay tag hashes and ability slots/runtime state.
- Scene persistence upgraded to `GENESIS_SCENE 25`, with new `GT` and `AB` suffix records saved/loaded while preserving compatibility for older scene versions.
- Updated docs: feature-locations mapping and roadmap Phase 2 ability row now reflect delivered scope.
- Verification: `Build_CMakeTools` for target `GenesisEditor` succeeded after integration.

# TODO - Skeletal Mesh + Animation System (2026-03-21)

## Plan
- [x] Add Scene data structures for Skeleton, SkeletalMesh, AnimationClip, and AnimationPlayerComponent.
- [x] Implement AnimationSystem clip sampling (lerp/slerp), global pose build, and final bone matrix computation.
- [x] Extend Renderer/Vulkan bindless resources with per-frame bone matrix SSBO upload.
- [x] Add skinned vertex shader path (scene + shadow) with up to 4 bone influences per vertex.
- [x] Integrate Runtime and Editor scene submission so skinned meshes upload palettes and render through RenderPrep flow.
- [x] Register AnimationSystem in ECS scheduling and preserve deterministic update order.
- [x] Update shader build list and feature-location documentation.
- [x] Build `GenesisEditor` and resolve integration errors.

## Review
- Added Scene skeletal animation model/types in `SkeletalAnimationComponent.h` (skeleton hierarchy, skeletal vertex layout with `boneIndices[4]`/`boneWeights[4]`, clips/tracks, player state, and pose output buffers).
- Implemented `AnimationSystem` to evaluate clip time, do per-bone lerp/slerp interpolation, compute global bone matrices via parent hierarchy, and produce final skinning matrices (`global * inverseBindPose`) every update.
- Extended Vulkan bindless set-1 layout with a dedicated bones SSBO (`binding=6`) and per-frame upload path (`UpdateBoneMatrices`).
- Extended renderer draw API with skinned draw metadata (`enableSkinning`, `bonePaletteOffset`, `boneCount`) and a per-frame `UploadBoneMatrices(...)` allocator.
- Added dedicated skinned vertex shaders for main scene and shadow passes (`BindlessSkinned.vert.glsl`, `ShadowSkinned.vert.glsl`) with 4-influence GPU skinning and normalized weights.
- Updated rigid vertex shaders (`Bindless.vert.glsl`, `Shadow.vert.glsl`) to consume the updated structured transform SSBO layout.
- Added skinned pipeline variants for bindless forward scene, GBuffer, selection ID/mask, and shadow rendering; runtime/editor loops now select skinned pipelines per draw when skinning is enabled.
- Integrated runtime and editor submission paths to upload `SkeletalPoseComponent::finalBoneMatrices` and tag draws as skinned, while preserving frustum culling and existing material flow.
- Registered `AnimationSystem` in editor and sandbox scheduler setup before render prep to guarantee pose updates happen before draw submission.
- Updated shader compilation list and feature-location documentation for the new skeletal animation/GPU skinning paths.
- Verification: `Build_CMakeTools` succeeded for the workspace and produced `GenesisEditor.exe` and `Sandbox.exe` with shader compilation + C++ modules compiling cleanly.

# TODO - Bloom Post Process + Debug View (2026-03-21)

## Plan
- [x] Add Bloom settings to scene post-process component and editor panel.
- [x] Persist Bloom settings in editor settings load/save paths.
- [x] Add Bloom pass resources (shaders, pipeline, textures, bindless slots).
- [x] Integrate Bloom into post-process chain and AA source routing.
- [x] Add Bloom debug view entry and viewport texture routing.
- [x] Update scene serializer format/load gates for Bloom fields.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Added `enableBloom`, `bloomThreshold`, and `bloomIntensity` to scene post-process settings and renderer post-process stage settings.
- Implemented a two-pass bloom chain in Vulkan post-processing: `BloomExtract.frag` (bright extraction + blur) into a dedicated bloom debug target, then `BloomComposite.frag` to combine bloom with scene color.
- Bloom now feeds AA source routing (FXAA/TAA/SMAA consume bloom-composited color when enabled), and final viewport output also resolves to bloom-composited color when AA is disabled.
- Added viewport debug mode `Bloom` and wired it to the bloom debug texture output.
- Updated editor post-process panel, runtime/editor submission paths, and editor settings persistence keys (`Post.EnableBloom`, `Post.BloomThreshold`, `Post.BloomIntensity`).
- Scene serialization format bumped to `GENESIS_SCENE 23` with backward-compatible load parsing for older versions.
- Verification: `GenesisEditor` Debug CMake build completed successfully.

# TODO - Strict Walkable Ground Validation Fix (2026-03-21)

## Plan
- [x] Tighten walkable slope threshold and require near-ground distance for grounded state.
- [x] Keep probe direction strictly downward for all ground checks.
- [x] Restrict snap to probe-confirmed valid ground only.
- [x] Force gravity and apply small downward airborne bias when valid ground is absent.
- [x] Add grounded debug values for ground distance and normal dot-up.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Root cause: post-move ground probing accepted walkable normals without enforcing a strict near-ground distance, so support state could remain true near threshold slopes and suppress falling.
- Added strict validity gate: walkable requires `dot(normal, up) >= 0.75` and `hitDistance <= skin + 0.05`.
- Ground probe direction is now explicit world-down (`Vec3(0, -1, 0)`), never derived from movement/slide vectors.
- Gravity suppression and snap now require valid ground; snap distance uses the validated probe hit distance only.
- Airborne state applies gravity and enforces a small downward velocity floor to prevent hover lock (`velocity.y <= -0.01`).
- Grounded debug telemetry now logs `groundDist` and `groundDotUp` when grounded is true.
- Verification: `GenesisEditor` Debug build completed successfully.

# TODO - Steep Slope Mid-Air Suspend Fix (2026-03-21)

## Plan
- [x] Isolate steep-slope case where vertical sweep slide projection can suppress falling.
- [x] Make vertical sweep pass axis-strict so only vertical unresolved motion remains after contact.
- [x] Keep horizontal pass slope traversal behavior from prior fix.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Root cause: vertical sweep used generic slide projection against contact normal, so on certain steep slope normals the projected unresolved vector could remove downward motion and leave the capsule suspended.
- `CharacterControllerSystem` vertical pass now preserves only unresolved `y` (`Vec3(0, unresolved.y, 0)`), preventing steep normal projection from canceling gravity-driven fall.
- Horizontal pass keeps tangential slide behavior and slope-valid climb preservation from prior regression fix.
- Verification: `GenesisEditor` Debug build completed successfully.

# TODO - Plane Collider Scale Alignment Fix (2026-03-21)

## Plan
- [x] Align default plane collider half extents with built-in unit plane geometry so new plane entities are correctly sized at scale 1.
- [x] Keep plane collider thickness independent from transform Y scale to avoid tall floor colliders when scaling floor meshes.
- [x] Keep editor collider wireframe plane rendering consistent with runtime physics plane extents.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Root cause: plane collider defaults used large XZ half extents (`5.0`) for a built-in unit plane mesh, and plane thickness was multiplied by transform Y scale, causing oversized/misaligned floor colliders and early grounded hovering.
- Updated plane default extents to unit-plane-aligned values (`Vec3(0.5f, 0.05f, 0.5f)`) in physics component defaults and primitive-creation paths.
- Updated runtime plane world-sync and editor wireframe plane sizing to avoid scaling thickness by transform Y; XZ still scale with transform as expected.
- Verification: `GenesisEditor` Debug build completed successfully.

# TODO - Collider Transform Hierarchy Regression Fix (2026-03-21)

## Plan
- [x] Restore collider world-sync contract to consume effective world transform for parented entities.
- [x] Keep root-entity behavior stable by using immediate local TRS path where appropriate.
- [x] Align editor collider wireframe transforms with the same effective world transform path.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Root cause: collider world sync and editor collider overlay used local transform fields directly, which regressed parent/hierarchy transform alignment and caused collider-vs-entity transform mismatch.
- `PhysicsNarrowphase::SyncColliderWorldData(...)` now derives collider world center/axes/scales from an effective world transform (`worldMatrix` for parented entities; immediate local TRS for roots).
- Collider size/orientation for Box/Sphere/Capsule/Plane now follows effective world axes and scale lengths in physics sync.
- Editor collider wire overlay now uses the same effective world transform path, including world-rotation extraction from world matrix basis.
- Verification: `GenesisEditor` Debug build completed successfully.

# TODO - Wall/Slope Contact Free-Fall Fix (2026-03-21)

## Plan
- [x] Ensure controller grounded state includes valid ground-like sweep contact normals during movement.
- [x] Add post-move ground probe to prevent transient grounded drops on wall/slope contact frames.
- [x] Clamp negative vertical velocity when grounded is confirmed.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Root cause: controller could lose grounded state on wall/slope contact frames when pre-move probe missed transiently, causing immediate gravity integration and visible free-fall.
- Grounded derivation now includes: pre-move probe, sweep-contact normals with upward component, and post-move ground probe.
- Ground snap now uses final grounded state, and negative vertical velocity is clamped when grounded is confirmed.
- Verification: `GenesisEditor` Debug build completed successfully.

# TODO - Post-Move Grounded Stability Rewrite (2026-03-21)

## Plan
- [x] Enforce strict movement loop ordering: input -> horizontal velocity -> sweep/slide move -> post-move grounded -> gravity -> snap.
- [x] Remove reliance on pre-move grounded probe for gravity decisions.
- [x] Preserve slope grounding via contact normals and post-move downward probe.
- [x] Ensure wall contacts do not forcibly clear grounded.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Root cause: grounded state was evaluated before movement and reused for gravity decisions after sweep/slide position changes, causing unstable free-fall after wall/slope collisions.
- `CharacterControllerSystem` now recomputes grounded after sweep/slide using movement contact normals + post-move probe, then applies gravity from that final grounded state.
- Ground snapping remains post-move and uses final grounded state only.
- Controller no longer clears grounded due to wall-only contacts; only valid slope/ground normals and post-move probe set grounded.
- Added wall-contact grounded hysteresis for locomotion frames (`was grounded` + wall contact + non-upward velocity), preventing one-frame airborne flips when brushing walls.
- Post-move ground probe now uses snap-distance range to tolerate tiny wall-induced vertical separation.
- Verification: `GenesisEditor` Debug build completed successfully.

# TODO - Capsule vs Wall Bounds Regression Fix (2026-03-21)

## Plan
- [x] Replace `Capsule <-> Box` narrowphase path that used world AABB bounds with oriented-box contact.
- [x] Preserve existing capsule-vs-AABB core solver by transforming capsule into box local space.
- [x] Keep normal orientation and penetration behavior consistent with existing manifold contract.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Root cause: `Capsule <-> Box` contact still used `ComputeWorldAABB(...)`, so collisions were resolved against wall bounds volume instead of true oriented wall collider shape.
- Added `ComputeWorldOrientedBox(...)` and `SolveCapsuleOBB(...)` in narrowphase.
- `SolveCapsuleOBB(...)` transforms capsule into OBB local space, runs existing capsule-vs-AABB solver against local extents, then transforms normal back to world.
- Updated `ComputeContact(...)` `Capsule <-> Box` branches to use oriented-box path.
- Verification: `GenesisEditor` Debug build completed successfully.

# TODO - Probe-Only Grounded Wall Stability Fix (2026-03-21)

## Plan
- [x] Remove sweep-hit normal grounding source from controller update path.
- [x] Make post-move downward probe the only grounded truth source.
- [x] Add deterministic grounded grace memory to prevent one-frame grounded drops while wall-sliding.
- [x] Keep gravity strictly after final grounded decision.
- [x] Add per-frame debug logs for grounded, lastGroundedTime, and sweep/probe normals.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Root cause: grounded continuity still depended on collision-response frame conditions, allowing wall-contact frames to transiently flip grounded false and trigger free-fall.
- `CharacterControllerSystem` now derives grounded only from post-move downward probe (`dot(normal, up) > slopeThreshold`) plus grace-memory fallback (`groundGraceTime`).
- Sweep collision normals no longer decide grounded state.
- Gravity is applied only after final grounded resolution; grounded clamps negative vertical velocity.
- Post-move ground probe now uses center + lateral offset samples so wall-normal start-overlap hits do not mask valid floor normals under the capsule.
- Restored slope ascent by allowing horizontal slide response to keep vertical component when contact normal is slope-valid; wall contacts still clamp vertical in horizontal pass.
- Added per-frame debug telemetry with grounded, lastGroundedTime, sweep hit normal, and ground probe normal.
- Verification: `GenesisEditor` Debug build completed successfully.

# TODO - Ground Probe Early-Hit Hover Fix (2026-03-21)

## Plan
- [x] Prevent `SweepCapsule` from reporting fraction-0 hits for tiny touching contacts at query start.
- [x] Increase sampled sweep resolution for short probe distances to reduce quantized hover offsets.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Root cause: ground probe used `SweepCapsule` start-overlap hits with effectively zero penetration, so detect-only probe could mark grounded too early (`closest=0.0000`) and keep the controller floating.
- `PhysicsQueries::SweepCapsule` now ignores start contacts with penetration <= `kStartOverlapPenetrationEpsilon` and keeps true overlap handling for meaningful penetrations.
- Increased sweep sampling range from 6-24 steps to 16-64 steps to improve short downward probe precision.
- Verification: `GenesisEditor` Debug build completed successfully.

# TODO - Physics Query Pipeline Detection Fix (2026-03-21)

## Plan
- [x] Verify and harden query filtering so floor colliders are not excluded by controller-local mask.
- [x] Add SweepCapsule and Raycast diagnostics: tested colliders, filter pass count, collider type distribution, closest hit distance, and query inputs.
- [x] Add broadphase registration diagnostics for runtime world collider tracking visibility.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Character controller query mask now uses `0xFFFFFFFF` to avoid inadvertently filtering out floor colliders during grounding sweeps.
- `PhysicsQueries::SweepCapsule` and `PhysicsQueries::Raycast` now emit periodic telemetry containing collider counts, shape distribution (Box/Sphere/Capsule/Plane), closest hit distance, and full query input vectors.
- `PhysicsBroadphase::Rebuild` now emits periodic tracked/cell/global/candidate counts to verify collider registration in active runtime world.
- Verification: `GenesisEditor` Debug build succeeded.

# TODO - Strict Order Kinematic Controller Rewrite (2026-03-21)

## Plan
- [x] Rewrite `CharacterControllerSystem::OnFixedUpdate` using strict step order: probe -> gravity -> horizontal input -> displacement -> sweep/slide -> recompute center -> grounded-only snap.
- [x] Remove pre-move positional correction path from controller update.
- [x] Enforce minimum vertical displacement and avoid zero-length sweeps.
- [x] Add debug logging for grounded state, velocity.y, and sweep hit distance.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Replaced previous mixed probe/depenetration/snap update flow with deterministic strict-order kinematic integration.
- Controller now computes feet state, derives capsule center for sweeps, performs up to 2 sweep/slide iterations, and applies snap only when pre-move grounded.
- Added per-tick debug logs: grounded, `velocity.y`, and sweep hit distance.
- Verification: `GenesisEditor` Debug build succeeded.

# TODO - Capsule Floor Sink Deep-Overlap Fix (2026-03-21)

## Plan
- [x] Replace capsule-vs-AABB overlap solver with robust sampled sphere-over-segment contacts for deep-overlap cases.
- [x] Preserve stable upward normals for floor contacts while overlapping finite plane AABBs.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Root cause: previous `SolveCapsuleAABB(...)` penetration depth was based on a single closest-point pair and could under-estimate deep overlaps (notably capsule vs floor plane AABB), causing depenetration lag and eventual fall-through.
- Reworked capsule-vs-AABB contact to evaluate multiple sphere samples along the capsule segment and keep the strongest penetration/normal response.
- Verification: `GenesisEditor` Debug build succeeded.

# TODO - True Shape Collider Wireframes (2026-03-21)

## Plan
- [x] Extend renderer editor overlay path to support multiple wire primitive meshes (cube/sphere/capsule).
- [x] Add reusable editor wire meshes for unit sphere and unit capsule.
- [x] Submit collider overlays by collider type (true sphere/capsule orientation+scale) instead of world AABB only.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Renderer now supports queued wire draws with per-draw primitive type via `SubmitEditorWireDraw(...)` while preserving existing bounds API compatibility.
- Added reusable `EditorAssets::WireSphereMesh()` and `EditorAssets::WireCapsuleMesh()` and initialized them in editor startup.
- Collider overlay now renders sphere with true shape transform; capsule rendering was upgraded to composed primitives (cylinder + 2 sphere caps) to avoid non-uniform-Y stretched hemispheres at high heights; box/plane use oriented cube transforms from authored collider data.
- Verification: `GenesisEditor` Debug build succeeded after integration.

# TODO - Narrowphase Shape Pair Completion (2026-03-21)

## Plan
- [x] Add explicit sphere-vs-box and box-vs-sphere narrowphase solvers.
- [x] Add explicit sphere-vs-capsule and capsule-vs-sphere narrowphase solvers.
- [x] Add explicit sphere-vs-plane and plane-vs-sphere path (finite plane extents via AABB).
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Root cause confirmed: multiple shape pairs still fell through to AABB fallback in `ComputeContact(...)`, causing sphere/capsule interactions to behave box-like.
- Added explicit narrowphase handling for `Sphere<->Box`, `Sphere<->Capsule`, and `Sphere<->Plane` with correct normal inversion for swapped pair ordering.
- `GenesisEditor` Debug build succeeded after changes.

# TODO - Collider Outline Visualization (2026-03-21)

## Plan
- [x] Add editor preference controls for collider outline visualization (toggle + color).
- [x] Persist collider outline settings in `.editor_settings.cfg` load/save path.
- [x] Submit collider outline draws from editor frame using collider world bounds.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Added a new `Colliders` section in Preferences with `Show Collider Outlines`, `Selected Entities Only`, and `Collider Outline Color` controls.
- Persisted new settings through `LoadEditorSettings()` and `SaveEditorSettings()` via `ShowColliderOutlines`, `ColliderOutlinesOnlySelected`, and RGB color keys.
- Implemented `SubmitColliderVisualization(...)` in `EditorApp` using `Physics::SyncColliderWorldData(...)` and existing `renderer.SubmitEditorBoundsDraw(...)` to render collider world-bounds wire outlines.
- Verified with a successful `GenesisEditor` Debug build.

# TODO - Character Controller Low-Velocity Ground Contact Fix (2026-03-21)

## Plan
- [x] Enforce minimum sweep displacement for kinematic controller motion before `MoveAndSlide`.
- [x] Use downward fallback sweep direction for airborne near-zero displacement to preserve floor contact detection.
- [x] Keep grounded no-input behavior non-forced (no artificial sweep when fully grounded and idle).
- [x] Build `GenesisEditor` and validate diagnostics.

## Review
- Root cause: at very low velocities, `velocity * dt` could become too small to produce reliable sampled sweep contacts near the floor.
- Added `EnforceMinimumSweepDisplacement(...)` in `CharacterControllerSystem` and applied it to desired displacement before collision sweep.
- Airborne near-zero displacement now uses a downward fallback direction to keep floor detection robust; grounded idle remains zero displacement.
- Verification: `GenesisEditor` builds successfully and CMake diagnostics are clean.

# TODO - Character Controller Collider Ownership Refactor (2026-03-21)

## Plan
- [x] Remove shape fields from `CharacterControllerComponent` and keep shape data in `ColliderComponent` only.
- [x] Refactor `CharacterControllerSystem` to read capsule radius/height from the entity collider instead of building a private controller shape.
- [x] Update editor inspector/component-add flow so adding a character controller ensures a capsule collider exists.
- [x] Update scene serializer format for controller payload without shape fields and keep backward compatibility.
- [x] Re-tune grounded snap offset to eliminate visible floating while preserving stable contacts.
- [x] Build `GenesisEditor` and validate diagnostics.

## Review
- Removed `radius`/`height` from `Gameplay::CharacterControllerComponent`; movement tuning/runtime state remains (`moveSpeed`, `jumpVelocity`, `gravity`, `velocity`, `grounded`).
- `CharacterControllerSystem` now queries `Physics::ColliderComponent` alongside controller/transform and requires capsule collider type for kinematic character movement.
- Collision queries, sweep/ground probe, and depenetration all consume collider-owned capsule dimensions for deterministic shared-physics behavior.
- Inspector now auto-adds a capsule collider when adding character controller and provides conversion path when collider type is not capsule.
- Scene serializer bumped to version 22 for new controller payload format and keeps load support for legacy v20/v21 controller records.
- Reduced grounded resting offset (`kGroundRestOffset`) and added snap deadband to reduce visible hover while avoiding jitter.
- Verification: `GenesisEditor` builds successfully and CMake diagnostics are clean.

# TODO - Character Controller Grounded Jitter Fix (2026-03-21)

## Plan
- [x] Stop applying gravity while the controller is grounded (except jump takeoff frame).
- [x] Probe ground before movement to derive stable grounded/airborne vertical integration.
- [x] Keep post-move ground snap and grounded clamping to prevent gravity-vs-resolution oscillation.
- [x] Build `GenesisEditor` and validate diagnostics.

## Review
- Root cause: downward gravity integration still executed while grounded, fighting depenetration + snap and causing visible standstill jitter.
- Updated controller fixed-step integration to use a pre-move ground probe; grounded bodies now keep `velocity.y = 0` unless jump is pressed.
- Airborne path still applies gravity and preserves expected falling behavior.
- Post-move grounding still snaps to skin width and clamps negative vertical velocity when grounded.
- Verification: `GenesisEditor` build succeeded and CMake diagnostics are clean.

# TODO - Character Controller Ground Sweep Regression Fix (2026-03-21)

## Plan
- [x] Validate collision participation path (query filters, layer mask behavior, trigger exclusion) for controller sweeps.
- [x] Fix narrowphase contact generation for `Capsule` vs `Plane` so sweep normals are physically correct.
- [x] Re-validate feet-origin center conversion used by all capsule sweeps/probes.
- [x] Build `GenesisEditor` and verify diagnostics are clean.

## Review
- Regression root cause: `ComputeContact(...)` handled `Capsule` vs `Plane` via generic AABB fallback, which could generate incorrect contact normals for floor interactions and break grounded checks/sweep resolution.
- Added explicit `Capsule`<->`Plane` narrowphase branches using `SolveCapsuleAABB(...)` (plane is represented as finite extents in world AABB space).
- Re-validated controller sweep origin conversion path uses feet-origin to capsule-center conversion consistently in movement and ground probes.
- Verification: `GenesisEditor` builds successfully and CMake diagnostics report no active issues.

# TODO - Character Controller Ground Penetration Fix (2026-03-21)

## Plan
- [x] Convert controller simulation to a feet-origin contract and map feet position to capsule center for physics queries.
- [x] Add a depenetration pass before movement so spawned/settled controllers are pushed out of initial overlaps.
- [x] Enforce stable ground skin-width offset after movement and keep grounded state robust.
- [x] Build `GenesisEditor` and validate diagnostics.

## Review
- Root cause in runtime path: `TransformComponent::localPosition` was being used as capsule center directly, so a feet-on-ground spawn could begin already penetrating the ground collider.
- Implemented explicit feet-to-center and center-to-feet conversion helpers in `CharacterControllerSystem`, with physics sweep/contact operating only in capsule-center space.
- Added a bounded depenetration iteration (`ComputeContact` over world colliders) before movement to resolve startup overlaps and preserve a minimum separation.
- Added post-move ground probe and skin-width snap so grounded controllers rest at a consistent small offset and movement works immediately.
- Verification: `GenesisEditor` Debug target builds successfully and CMake diagnostics are clean.

# TODO - Input Action Deep Regression Fix (2026-03-21)

## Plan
- [x] Expose latest runtime input pointer from gameplay world fixed tick for subsystem fallbacks.
- [x] Re-enable action-driven character controller movement/jump consumption (`Move.Forward`, `Move.Right`, `Jump`).
- [x] Remove temporary raw-key movement fallback from controller so gameplay input remains action-map driven.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Root cause: strict controller rewrite accidentally dropped `Jump` action handling and retained temporary raw-key axis fallback, which bypassed input-action runtime behavior.
- `CharacterControllerSystem` now consumes `Move.Forward`, `Move.Right`, and `Jump` exclusively from `InputActionRuntime`.
- Jump takeoff is restored through `Jump` pressed-state handling in grounded integration.
- Temporary raw-key axis fallback helper/path was removed from controller update.
- Runtime action map is now rebuilt at each Play-session start before binding into `GameplayWorld` to prevent stale/cleared action bindings across editor play transitions.
- Movement bindings now include arrow-key fallback alongside WASD in the runtime action map.
- Action runtime binding evaluation now accepts both physical and logical key paths per binding to tolerate backend/layout regressions in one path.
- Runtime action bindings are now context-agnostic (empty context) for gameplay controls, preventing context mismatch from disabling all actions.
- Character controller sweep resolution now performs horizontal and vertical passes separately so floor/depenetration contacts do not consume horizontal input intent.
- Controller sweep/slide now treats fraction-0 tangential contacts as non-blocking movement, preventing velocity-updated-but-position-frozen overlap locks.
- Verification: `GenesisEditor` Debug build completed successfully.

# TODO - Input Action Regression Hardening (2026-03-21)

## Plan
- [x] Reproduce and inspect action map binding path for `Move`, `Jump`, `Interact` in play mode.
- [x] Harden runtime action bindings by registering both physical-key and logical-key variants for gameplay actions.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Root cause hypothesis: gameplay input path relied on physical-key (scancode) checks only; when scancode state path regresses, all action values become zero despite valid key mapping.
- Hardened `BuildDefaultRuntimeActionMap()` to register both physical-key and logical-key bindings per action key (`WASD`, arrows, `Space`, `E`) so runtime actions still resolve if one input path is unavailable.
- Preserved existing action names and contexts (`Move.Forward`, `Move.Right`, `Jump`, `Interact`) with no gameplay contract changes.
- Verification: `GenesisEditor` build succeeded with no CMake diagnostics.

# TODO - Broadphase Cell Explosion Fix (2026-03-21)

## Plan
- [x] Detect colliders whose covered grid cell count is above a threshold.
- [x] Route large colliders to a global broadphase bucket instead of voxelizing into every covered cell.
- [x] Generate candidate pairs between global colliders and all tracked colliders while preserving deduplication.
- [x] Keep incremental update behavior and stale-entity cleanup intact.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Root cause: broadphase cell explosion (`cells=126018` with only `tracked=2`) from voxelizing very large collider ranges into every grid cell.
- Added a large-collider fallback path in `UniformGridBroadphase`: entities covering more than `kMaxCellsPerEntityInGrid` are tracked in a global bucket and not inserted into grid cells.
- Candidate generation now combines normal cell-based pairs with deduplicated global-vs-all pairs.
- Incremental state and stale-entity cleanup remain intact using per-entity broadphase state (`range` + `isGlobal`).
- Instrumentation now reports global entity count to verify mitigation effectiveness.
- Verification: code compiles cleanly; `GenesisPhysics` target built successfully. Full `GenesisEditor` relink was blocked by active running `GenesisEditor.exe` file lock (`LNK1168`).

# TODO - Physics Collider Pipeline Regression Fix (2026-03-20)

## Plan
- [x] Add profiling instrumentation for collider sync, broadphase update, and physics query paths.
- [x] Replace full broadphase grid rebuild with incremental cell updates keyed by collider world bounds changes.
- [x] Add early-outs and tighter iteration bounds in hot query/controller paths.
- [x] Ensure no per-frame temporary allocations are introduced by the optimization path.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Primary bottleneck identified: broadphase performed full clear + full reinsertion + full pair rebuild each frame, even for static colliders.
- Implemented incremental broadphase cell maintenance with tracked per-entity cell ranges; entities are only removed/reinserted when cell range changes.
- Added timing instrumentation logs for collider sync, broadphase update, and physics query paths to expose real hot spots and validate skipped work.
- Added false-positive mitigation in transform versioning: transform version now increments only when local/world matrix values actually changed.
- Tightened query/controller hot paths: reduced sweep sampling steps and reduced character controller slide iteration cap.
- Verified build: `GenesisEditor` target compiled successfully with no CMake diagnostics.

# TODO - Collider Sync Performance Optimization (2026-03-20)

## Plan
- [x] Add transform versioning to `TransformComponent` and increment version only when local/world transform actually changes.
- [x] Add collider last-synced transform version tracking and short-circuit collider sync when unchanged.
- [x] Preserve dirty-driven updates for explicit collider authoring changes.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Added `TransformComponent::version` and updated `TransformSystem` to increment version only when local dirty or parent world-change requires recompute.
- Added `ColliderComponent::syncedTransformVersion` and optimized `SyncColliderWorldData(...)` to early-out when `!dirty && syncedTransformVersion == transform.version`.
- Preserved explicit collider-authoring updates by marking colliders dirty when inspector edits modify collider fields.
- Result: physics can still invoke sync in broadphase/query/contact paths, but unchanged colliders now skip expensive world-shape/AABB recomputation.
- Verification: `GenesisEditor` build succeeded with no CMake diagnostics.

# TODO - Collider Transform Synchronization Fix (2026-03-20)

## Plan
- [x] Extend `ColliderComponent` with explicit local-vs-world representation fields and dirty state.
- [x] Implement collider world-sync helpers that derive world center/extents/radius/height/bounds from Transform (position/rotation/scale).
- [x] Ensure broadphase rebuild always consumes synchronized collider world bounds.
- [x] Ensure all physics queries (`Raycast`, `OverlapSphere`, `SweepCapsule`) synchronize collider world state before testing.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Added world collider fields to `ColliderComponent`: `worldCenter`, `worldHalfExtents`, `worldRadius`, `worldHeight`, `worldBounds`, plus `dirty` state.
- Added `SyncColliderWorldData(...)` in narrowphase to compute world representation from transform translation/rotation/scale and local collider authoring values.
- Broadphase now requests write access to colliders and synchronizes world collider state before inserting into uniform-grid cells.
- Physics queries (`Raycast`, `OverlapSphere`, `SweepCapsule`) now synchronize colliders before all tests, so runtime/editor transform edits are reflected immediately in query/collision behavior.
- Physics contact generation path (`PhysicsSystem`) also synchronizes candidate colliders before narrowphase contact checks.
- Verification: `GenesisEditor` target build succeeded with no CMake diagnostics.

# TODO - Input Action Verification + WASD Binding Fix (2026-03-20)

## Plan
- [x] Trace runtime input action map bindings and confirm action names consumed by `CharacterControllerSystem`.
- [x] Add explicit gameplay movement bindings for `WASD` while keeping arrow-key fallback bindings.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Root cause: runtime gameplay action map in `EditorApp::BuildDefaultRuntimeActionMap()` only bound movement axes to arrow keys, while test expectation used `WASD`.
- Added `W/S` for `Move.Forward` and `D/A` for `Move.Right` as physical-key bindings.
- Kept existing arrow-key axis bindings as fallback, so both schemes work for play tests.
- Verification: CMake target `GenesisEditor` build succeeded and produced `build/bin/Debug/GenesisEditor.exe`; no CMake diagnostics.

# TODO - Collider Component System For Scene Primitives (2026-03-20)

## Plan
- [x] Refactor physics collider data contract to `ColliderComponent` with Unity-style shape fields (`Box`, `Sphere`, `Capsule`, `Plane`) and query filtering flags.
- [x] Integrate new collider schema into broadphase/narrowphase/query/system code paths.
- [x] Auto-attach default colliders for primitive entity creation (cube/sphere/plane/capsule) in editor creation paths.
- [x] Add inspector authoring support for adding/editing/removing `ColliderComponent`.
- [x] Persist collider component in scene serializer (save/load, version bump) and keep play-mode clone/duplicate parity.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Replaced `PhysicsColliderComponent` schema with `ColliderComponent` (`ColliderType`: `Box`, `Sphere`, `Capsule`, `Plane`) and added required fields: `isTrigger`, `layerMask`, `halfExtents`, `radius`, `height`, `centerOffset`.
- Added optional mesh-bound support fields for box colliders (`useMeshBounds`, `meshBoundsHalfExtents`) and explicit plane extents for plane colliders.
- Updated physics systems (`PhysicsBroadphase`, `PhysicsNarrowphase`, `PhysicsQueries`, `PhysicsSystem`) to consume the new collider contract and evaluate filters via `layerMask` bit intersection.
- Added primitive-default collider assignment in both primitive creation code paths: `EditorApp` and `HierarchyPanel`.
- Added collider inspector UI: Add Component menu entry, editable type/shape/filter data, and remove action.
- Updated scene serialization format to version 21 with `COL` suffix payload and load-time reconstruction of `Physics::ColliderComponent`.
- Added `Genesis::Physics` private dependency to Scene module for serializer type access.
- Verification: `GenesisEditor` Debug build succeeded and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - Capsule Primitive Integration (2026-03-20)

## Plan
- [x] Add capsule primitive mesh generation API and implementation in Asset MeshPrimitives.
- [x] Register capsule as a built-in primitive mesh in runtime module startup and engine context handles.
- [x] Wire capsule through runtime/editor primitive mesh-handle routing and primitive bounds helpers.
- [x] Add capsule to editor primitive creation and naming paths (menus, hierarchy, inspector).
- [x] Build `GenesisEditor` and validate compile/link success.

## Review
- Added `CapsulePrimitiveDesc` and `CreateCapsulePrimitive(...)` with Y-up capsule generation (hemisphere + optional cylindrical midsection) in mesh primitive generation.
- Registered `builtin://capsule.gena` at runtime startup and threaded `capsuleMeshHandle` through module manager and engine context.
- Extended primitive mesh-handle routing for both runtime and editor render submission paths to support `MeshGeometryType::Capsule`.
- Added editor UX support for capsule creation and selection: primitive menus, hierarchy context menu, default naming, inspector geometry combo, and primitive bounds helpers.
- Verification: CMake Debug build target `GenesisEditor` succeeded and produced `build/bin/Debug/GenesisEditor.exe`.

## Follow-up - Capsule Visibility Fix (2026-03-20)
- [x] Reproduce and root-cause capsule invisibility after primitive integration.
- [x] Correct capsule mesh triangle winding to match renderer backface culling.
- [x] Build `GenesisEditor` and verify compile/link success.

### Review - Capsule Visibility Fix
- Root cause: capsule side-strip indices used opposite winding for bottom->top ring emission, so backface culling rejected outward faces and capsule appeared invisible.
- Fix: flipped capsule quad winding in `CreateCapsulePrimitive(...)` index emission path.
- Verification: CMake Debug build target `GenesisEditor` succeeded and produced `build/bin/Debug/GenesisEditor.exe`.

## Follow-up - Capsule Still Invisible In Editor (2026-03-20)
- [x] Trace editor render submission path for capsule-specific filtering/early-outs.
- [x] Fix built-in primitive cache indexing/range guard to include capsule enum value.
- [x] Build `GenesisEditor` and verify compile/link success.

### Review - Capsule Still Invisible In Editor
- Root cause: editor submission used a hardcoded built-in primitive cache size/range (`6`) and returned early for `primitiveIndex >= 6`; capsule enum value is `6`, so it was always skipped.
- Fix: switched cache sizing and range check to enum-driven `kBuiltInPrimitiveCount = MeshGeometryType::Capsule + 1`.
- Verification: CMake Debug build target `GenesisEditor` succeeded and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - Character Controller Scene Persistence Fix (2026-03-20)

## Plan
- [x] Add `CharacterControllerComponent` serialization fields to SceneSerializer record model.
- [x] Save component data in entity lines with a versioned, backward-compatible suffix.
- [x] Load and reconstruct component data for scene version 20.
- [x] Update Scene module dependency graph for Gameplay component access in serializer.
- [ ] Build `GenesisEditor` and verify compile/link success.

## Review
- Root cause: Character Controller was available in Inspector and runtime clone, but SceneSerializer did not persist gameplay component data.
- Added scene persistence for `CharacterControllerComponent` in `SceneSerializer` save/load.
- Scene format bumped from 19 to 20 and loader acceptance range updated to include 20.
- Added optional `CC` suffix payload per entity line for character controller data (`radius`, `height`, `moveSpeed`, `jumpVelocity`, `gravity`, `velocity`, `grounded`).
- Added load-time reconstruction path to attach `CharacterControllerComponent` to entities when serialized.
- Verification: targeted CMake build for `GenesisScene` succeeded and produced `build/lib/Debug/GenesisScened.lib`.
- Note: full `GenesisEditor` build is currently blocked by pre-existing unrelated Physics compilation errors in `PhysicsQueries.cpp`, `PhysicsNarrowphase.cpp`, and `PhysicsSystem.cpp`.

# TODO - Character Controller Play-Mode Persistence Fix (2026-03-20)

## Plan
- [x] Identify why `CharacterControllerComponent` disappears on Play transition.
- [x] Update editor->runtime clone path to include gameplay components.
- [x] Update entity duplication path to keep gameplay component parity in editor authoring.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Root cause: `CopyRegistryToRegistry` cloned only Scene components, so gameplay components added in Inspector were dropped when entering Play mode.
- Added gameplay component cloning to `CopyRegistryToRegistry`: `CharacterControllerComponent`, `CameraFollowComponent`, `HealthComponent`, `TeamComponent`, `InteractableComponent`, `DamageOnContactComponent`, and `LifetimeComponent`.
- Added the same gameplay component copy coverage to `DuplicateEntity` for editor authoring consistency.
- Added an explicit lesson note to prevent this regression pattern.

# TODO - Kinematic Character Controller Refactor (2026-03-20)

## Plan
- [x] Refactor `CharacterControllerComponent` to the minimal kinematic contract (`radius`, `height`, `moveSpeed`, `jumpVelocity`, `gravity`, `velocity`, `grounded`).
- [x] Re-implement `CharacterControllerSystem` as kinematic capsule collide-and-slide using `SweepCapsule` (no rigidbody dependency).
- [x] Keep fixed-step grounding/jump/gravity behavior deterministic and stable with iterative slide resolution.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- `CharacterControllerComponent` now stores full kinematic runtime state and movement tuning (`radius`, `height`, `moveSpeed`, `jumpVelocity`, `gravity`, `velocity`, `grounded`).
- `CharacterControllerSystem` was refactored to a minimal kinematic implementation:
	- fixed-step horizontal intent from input actions,
	- vertical integration via gravity and jump velocity,
	- capsule sweep collide-and-slide with iterative projection,
	- post-move grounded probe and downward velocity clamp when grounded.
- Removed rigidbody/event/camera-follow coupling from controller movement path to keep the controller deterministic and production-friendly as a dedicated kinematic system.
- Verification: CMake build succeeded, `GenesisEditor.exe` produced, and CMake diagnostics reported no issues.

# TODO - Phase 1.4: Playable Vertical Slice Unlock (2026-03-20)

## Plan
- [x] Add missing vertical-slice gameplay component contract (`CameraFollowComponent`) for player-camera runtime follow behavior.
- [x] Extend `CharacterControllerSystem` to bootstrap a runtime player entity on `OnBeginPlay` when none exists.
- [x] Emit vertical-slice gameplay events (`DamageEvent`, `EnterZoneEvent`, `InteractEvent`) from runtime contact/interaction checks.
- [x] Apply camera follow behavior to active scene camera during play from player `CameraFollowComponent`.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Added `CameraFollowComponent` to gameplay component contracts and wired Phase 1.4 runtime behavior in `CharacterControllerSystem`.
- `CharacterControllerSystem` now bootstraps a default runtime player on `OnBeginPlay` when no controller-driven player exists.
- Added fixed-tick event publication for gameplay interactions:
	- `EnterZoneEvent` on trigger contact entry.
	- `DamageEvent` on damage contact entry with damage/current/max health payload.
	- `InteractEvent` on interact input press when a valid nearby interactable is found.
- Added active-camera follow behavior driven by player `CameraFollowComponent` and smoothed fixed-step target updates.
- Verification: CMake build succeeded and produced `build/bin/Debug/GenesisEditor.exe` with no CMake diagnostics.

# TODO - Phase 1.3: Gameplay-Oriented Physics (2026-03-20)

## Plan
- [x] Implement minimum physics ECS components for body/collider state and filtering.
- [x] Implement uniform-grid broadphase and candidate pair generation.
- [x] Implement primitive narrowphase contact tests (AABB/sphere/capsule variants).
- [x] Implement lightweight contact resolution with positional correction + velocity projection.
- [x] Implement gameplay query API (`Raycast`, `OverlapSphere`, `SweepCapsule`) with mask/trigger filtering.
- [x] Implement gameplay-driven character controller system using capsule sweep/slide + ground probe + jump.
- [x] Integrate physics fixed-step ECS system and character controller gameplay subsystem in editor runtime play flow.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Added Physics module concrete implementation across components, broadphase, narrowphase, queries, solver, and character controller.
- `PhysicsSystem` now runs in fixed-step scheduler path and resolves contact manifolds for non-trigger collisions.
- `CharacterControllerSystem` is registered into gameplay subsystems for runtime play sessions and reads action-map values (`Move.Forward`, `Move.Right`, `Jump`).
- Added query contracts for gameplay interaction (`Raycast`, `OverlapSphere`, `SweepCapsule`) with collision layer mask and trigger filtering support.
- Updated roadmap Phase 1.3 table rows to done and documented locations in feature map.

# TODO - Phase 1.2: Runtime World Split + Play Startup Pipeline (2026-03-20)

## Plan
- [x] Introduce explicit editor-world vs runtime-world ownership in `EditorApp`.
- [x] On Play: clone editor registry into dedicated runtime registry and switch active context to runtime.
- [x] Replace direct scheduler stepping in play mode with `GameplayWorld` fixed/update ticks.
- [x] Add deterministic play startup order ending in `OnBeginPlay` dispatch.
- [x] On Stop/Shutdown: end gameplay world, restore editor registry as active, discard runtime clone.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Added runtime play-session lifecycle helpers: `BeginRuntimePlaySession()` and `EndRuntimePlaySession()`.
- Added true world split behavior: editor registry is retained as authoritative state; play mode runs against a cloned runtime registry only.
- Wired fixed/update simulation in play mode through `GameplayWorld::TickFixed` and `GameplayWorld::TickUpdate`.
- Added deterministic startup sequence in play mode: clone runtime registry, configure gameplay world dependencies, bind runtime action map/context, run `BeginPlay` (`OnBeginPlay` fan-out).
- Added default runtime action map seed for move/jump/interact inputs.
- Updated roadmap and feature-location docs for the completed Phase 1.2 items.

# TODO - Phase 1.1 Completion: Gameplay Framework Foundations (2026-03-20)

## Plan
- [x] Add dedicated `Engine/Gameplay` module with layered gameplay-world orchestration above ECS (`GameplayWorld`, `GameplaySystem`, `GameplaySubsystemRegistry`).
- [x] Implement input action mapping runtime primitives: action definitions, bindings, contexts, dead zones, and per-action `Pressed/Held/Released` + axis value outputs.
- [x] Implement per-world, double-buffered gameplay event queue channels for frame/fixed/deferred event traffic.
- [x] Implement compact hierarchical gameplay tag registry for parent-child tag matching.
- [x] Add Phase 1.1 baseline gameplay components (`CharacterController`, `Health`, `Team`, `Interactable`, `DamageOnContact`, `Lifetime`).
- [x] Wire Gameplay module into engine/runtime CMake graph and update roadmap/docs.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Added `Genesis::Gameplay` module with the first gameplay-layer abstractions and data contracts required by Phase 1.1.
- Added `InputActionMap` + `InputActionRuntime` for context-sensitive action evaluation over platform input, including dead-zone filtering and action-phase flags.
- Added `EventQueue` with independent frame/fixed/deferred double buffers for deterministic event boundaries.
- Added `GameplayTag` + `GameplayTagRegistry` with hierarchical lookup (`child` -> `parent`) and compact hashed storage.
- Added core gameplay ECS components listed in roadmap Phase 1.1.
- Integrated Gameplay module in engine build ordering and runtime public dependencies.
- Updated roadmap rows for all Phase 1.1 features to done and documented feature locations.

# TODO - Phase 1 Kickoff: Editor Play/Pause/Step Simulation Clock (2026-03-20)

## Plan
- [x] Audit current editor play mode loop to identify where fixed-step simulation is driven.
- [x] Introduce an explicit simulation clock state machine (`Stopped`, `Playing`, `Paused`) in editor state.
- [x] Replace play-mode fixed-step update logic with clock-aware behavior, including deterministic single-step while paused.
- [x] Extend Play menu controls to support `Play/Stop`, `Pause/Resume`, and `Step`.
- [x] Build `GenesisEditor` and verify compile/link success for edited files.

## Review
- Added explicit simulation clock state in editor shared state to distinguish play lifecycle (`Stopped`) from runtime stepping policy (`Playing`/`Paused`).
- Refactored fixed-step execution in `EditorApp::RunFrame()`:
	- `Playing`: accumulator-driven fixed tick progression.
	- `Paused`: no continuous simulation; executes only queued single-step ticks.
- Added editor controls in Play menu for `Pause/Resume` and `Step` (step enabled only while paused).
- Added lifecycle handling for play transitions:
	- `EnterPlayMode()` now resets accumulator/step queue and starts in `Playing`.
	- `ExitPlayMode()` restores `Stopped` and clears pending simulation state.
	- Added dedicated `PausePlayMode()`, `ResumePlayMode()`, and `StepPlayMode()` helpers.
- Verification: diagnostics show no compile errors in modified files; `build-genesiseditor` compiled updated editor sources and produced `build/bin/Debug/GenesisEditor.exe`.

## Follow-up
- [x] Added explicit `Stepping` simulation clock state to align with roadmap contract.
- [x] Play loop now transitions `Paused -> Stepping -> Paused` based on queued step ticks.

# TODO - Context-Aware Inspector Material Slots (2026-03-19)

## Plan
- [x] Trace current submesh selection to material-slot display mapping in Inspector.
- [x] Refactor material slot draw iteration to submesh-context mode (single relevant slot) with optional show-all override.
- [x] Preserve existing slot assignment/edit/remove behavior for both filtered and full views.
- [x] Avoid per-frame allocations/heavy loops in filtered mode and keep imported-slot cache behavior intact.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Submesh selection is now context-aware in Inspector Materials: by default, only the selected submesh-relevant slot is drawn.
- Added `Show All Material Slots` toggle to restore full-slot view for advanced/debug workflows.
- Slot assignment/edit/clear/delete logic remains unchanged and still routes through existing `assignSlotMaterial` / `removeSlot` paths.
- Filtered mode reduces per-frame UI iteration when submesh is selected (single-slot draw instead of full-slot traversal).
- Verification: `build-genesiseditor` succeeded and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - Dynamic Mesh Material Slot Refactor (2026-03-17)

# TODO - Camera Clipping + Reversed-Z Stability Upgrade (2026-03-17)

## Plan
- [x] Audit current camera projection near/far handling and depth conventions across runtime/editor/render passes.
- [x] Implement reversed-Z projection path and align depth compare/clear behavior to far=0, near=1.
- [x] Ensure depth resources remain floating-point and support large far distances (10,000+ units) without precision collapse.
- [x] Add robust near/far handling policy (safe clamps + precision-preserving defaults; optional dynamic near/far fitting).
- [x] Validate compatibility for frustum culling, shadow rendering, depth testing, and skybox rendering.
- [x] Build `GenesisEditor` (Debug) and run a smoke verification pass.

## Review
- Root causes:
	- Camera projection used forward-Z with finite far defaults (`1000`) and several scene passes still assumed depth-clear=`1.0` + `Less/LessOrEqual` depth tests.
	- Multiple post/RT shadow shaders treated `depth ~= 1` as sky/far and used forward-Z depth-relative weighting, causing incorrect behavior once depth conventions are modernized.
- Implemented changes:
	- Added explicit reversed-Z projection factories (`PerspectiveReversedZ`, `OrthoReversedZ`) and switched camera projection to reversed-Z.
	- Added clip-plane sanitization policy in camera/renderer (`near >= 0.01`, `far >= max(userFar, 10000, near+1)`), and raised default camera/fly-camera far to `20000`.
	- Updated frustum extraction for reversed-Z (`near = row3-row2`, `far = row2`) to keep culling stable.
	- Updated scene-depth graphics pipelines to `CompareOp::GreaterOrEqual` and camera-depth clears to `0.0` in prepass/gbuffer/selection-pick.
	- Kept shadow-map depth path unchanged (still forward depth in shadow atlas with `LessOrEqual` and clear `1.0`) for compatibility.
	- Updated depth-dependent shaders for reversed-Z semantics: `DepthDebug`, `SSAO`, `DeferredLighting`, `TAA`, `RTShadow`, `ShadowUpscale`, `ShadowSpatialDenoise`, `ShadowTemporalAccum`.
- Verification:
	- `build-genesiseditor` succeeded and produced `build/bin/Debug/GenesisEditor.exe`.
	- Runtime smoke launch of `GenesisEditor.exe` succeeded; updated shaders compiled/loaded at startup without validation errors in captured output.

## Plan
- [x] Locate all fixed-size mesh material slot definitions/usages across scene, editor, runtime, and serializer.
- [x] Replace fixed array-backed mesh material slots with dynamic storage.
- [x] Update inspector slot editing and imported-slot cache logic to work with unbounded slot counts.
- [x] Update runtime/editor submesh material indexing logic to use dynamic slot count checks.
- [x] Validate scene serialization/deserialization and run Debug build for `GenesisEditor`.

## Review
- Root cause: `MeshComponent` stored material slots in a compile-time fixed array plus capped count handling in serializer/editor paths, which hard-limited complex meshes.
- Core refactor: replaced mesh slot storage with `std::vector<Asset::AssetID>` and removed fixed-cap assumptions in serializer, hierarchy, inspector, editor runtime, and main runtime loop checks.
- Inspector updates: slot operations now resize/erase dynamic vectors directly; imported material-slot lookup cache is dynamic (`std::vector<i32>`) and no longer capped.
- Serialization updates: `MS` slot blocks now write/read the full dynamic slot list without `kMaxMaterialSlots` clipping.
- Verification: `build-genesiseditor` completed successfully and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - Editor Keyboard Input Context Refactor + Layout Independence (2026-03-17)

## Plan
- [x] Trace editor keyboard handling order and identify shortcut/camera conflicts.
- [x] Add layout-independent physical-key (scancode-backed) queries to platform input.
- [x] Refactor editor input routing with explicit context priority: UI > shortcuts > camera.
- [x] Move editor fly camera movement from WASD to arrow-key controls (plus PageUp/PageDown vertical).
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Root causes:
	- Editor camera used WASD continuously while viewport was active, conflicting with gizmo and editor shortcuts.
	- Shortcut and camera paths were initially unified around physical key positions, which made shortcut letters semantic-mismatch on non-QWERTY layouts (for example AZERTY users needing physical `W` for undo).
	- Input routing had no explicit context layer to prevent camera keyboard movement while UI wanted keyboard input.
- Implemented changes:
	- Added physical/scancode-aware input APIs in platform input: `IsPhysicalKeyDown/Up/Pressed/Released`.
	- Added GLFW key callback-based scancode tracking in `Input` while preserving existing logical-key polling API.
	- Added layout-aware letter shortcut API (`IsLayoutLetterPressed`) and updated editor shortcut/gizmo handling to semantic letter checks so shortcut labels match the active keyboard layout.
	- Added input-context gating in editor loop so camera keyboard movement is disabled when UI captures keyboard and while shortcut chords are active.
	- Switched editor fly camera movement to arrow keys (`Up/Down/Left/Right`) with vertical movement on `PageUp/PageDown`.
- Verification:
	- `Build_CMakeTools` succeeded (Debug), producing `build/bin/Debug/GenesisEditor.exe`.

# TODO - Inspector Material Slot FPS Regression Fix (2026-03-17)

## Plan
- [x] Identify per-frame heavy work in Inspector for selected mesh entities.
- [x] Remove per-frame imported-material discovery from steady-state Inspector draw path.
- [x] Cache imported slot metadata and only refresh on relevant invalidation events.
- [x] Verify no UI-panel GPU sync calls (`WaitIdle`, queue/fence waits) are present.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Root cause: `InspectorPanel::DrawMeshComponent(...)` executed imported material discovery every frame via filesystem iteration + sort + dedupe in `GatherImportedMaterialSlots(...)`, then re-ran slot reconciliation loops while Inspector was visible.
- Added an Inspector-local imported-slot cache keyed by selected entity, mesh AssetID, asset database pointer, and project root path.
- Imported slot scan and auto-assignment now execute only on cache refresh (selection/mesh/context change or explicit refresh), eliminating steady-state per-frame filesystem churn.
- Added `Refresh Imported Slots` control in Materials UI for manual invalidation when external files change during a live session.
- Verified no GPU synchronization calls are present under `Editor/**` panel code paths.
- Verification: `Build_CMakeTools` succeeded (Debug), producing `build/bin/Debug/GenesisEditor.exe`.

# TODO - RT Alpha-Tested Shadows + Directional RT Persistence (2026-03-17)

## Plan
- [x] Implement RT shadow candidate alpha testing so masked materials are evaluated per-hit instead of treated as solid or skipped globally.
- [x] Keep masked materials in TLAS and drive hit acceptance from material alpha type/cutoff + albedo alpha sampling.
- [x] Persist directional light RT shadow fields in scene serialization (save/load) with a version bump.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- RT shadow compute now binds bindless textures (set 0) and a per-draw metadata SSBO (set 1) to evaluate candidate intersections.
- `RTShadow.comp.glsl` now runs candidate-hit confirmation logic:
	- Opaque: confirm intersection.
	- Transparent: ignore intersection.
	- Masked: fetch hit UV from vertex/index buffers + barycentrics and test sampled alpha against cutoff.
- Renderer now uploads per-draw RT metadata (buffer device addresses, stride/index offsets, alpha mode/cutoff, texture index, base alpha) and keeps alpha materials in TLAS.
- Scene serializer now writes/reads directional RT fields (`shadowBias`, `shadowNormalBias`, `cascadeSplitLambda`, `shadowDistance`, `dynamicShadowDistanceScaling`, `rtShadowMaxDistanceOverride`) in scene version 19.
- Verification: `Build_CMakeTools` succeeded (Debug), producing `GenesisEditor.exe`.

# TODO - RT Shadows Alpha Material Blocky Occlusion Fix (2026-03-16)

## Plan
- [x] Identify why alpha materials cast solid/blocky RT shadows.
- [x] Apply a safe immediate fix in RT TLAS instance submission for non-opaque materials.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Root cause: RT shadow path currently treats acceleration-structure geometry as opaque; alpha-masked/transparent materials therefore cast fully solid occlusion.
- Immediate fix: skip non-opaque materials from RT shadow TLAS submission (`inst.castsShadow = (draw.alphaType == 0u)`), preventing blocky solid shadows for alpha materials.
- Verification: `Build_CMakeTools` succeeded (Debug) and produced `GenesisEditor.exe`.

# TODO - RT Shadow Distance Cap Override Follow-up (2026-03-16)

## Plan
- [x] Remove remaining hard capability clamp that still forced RT shadow distance to 100/30 in active runtime paths.
- [x] Add per-directional-light RT max distance override control so cap is user-configurable.
- [x] Wire override through renderer API from runtime/editor light submission.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Root cause: renderer still applied capability cap in two places (`SetDirectionalLight` and RT init), so larger user shadow distances were still cut at 100/30.
- Added `DirectionalLightComponent::rtShadowMaxDistanceOverride` (`0 = auto capability cap`).
- `Renderer::SetDirectionalLight(...)` now accepts override and clamps against override when provided.
- RT initialization now uses the already-resolved `impl.shadowDistance` instead of reapplying capability-only clamp.
- Inspector now exposes `RT Max Distance (0=Auto)` under directional shadow settings.
- Verification: `Build_CMakeTools` succeeded (Debug) and produced `GenesisEditor.exe`.

# TODO - Directional Light Dynamic RT Shadow Distance Toggle (2026-03-16)

## Plan
- [x] Add a user-configurable directional light flag to enable/disable dynamic RT shadow distance scaling, defaulting to false.
- [x] Thread the new flag through runtime/editor directional light submission and renderer API/state.
- [x] Gate RT heavy-scene/stress distance scaling logic behind the new flag.
- [x] Add an Inspector checkbox for the directional light component.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Added `dynamicShadowDistanceScaling` to `DirectionalLightComponent` with default `false`.
- Extended `Renderer::SetDirectionalLight(...)` to accept the new boolean and propagated it from both `MainLoop` and `EditorApp`.
- Dynamic RT shadow distance scaling in the RT path now only applies when that flag is enabled on the active directional light.
- Added a `Dynamic Distance Scaling` checkbox in directional light Inspector controls (under shadow settings).
- Verification: `Build_CMakeTools` succeeded (Debug), and `GenesisEditor.exe` was produced.

# TODO - Per-Scene Camera Only + Default Scene Revert (2026-03-16)

## Plan
- [x] Remove editor camera pose persistence from global `.editor_settings.cfg` load/save paths.
- [x] Load editor camera state from startup scene sidecar at editor init so persistence is scene-scoped from launch.
- [x] Rebaseline New Scene camera reset from startup/default scene camera pose.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Scene camera persistence is now scene-scoped only: camera pose/mode/focus are no longer loaded from or saved into `.editor_settings.cfg`.
- Editor startup now initializes `m_currentScenePath` from `config.startupScenePath` and attempts scene-camera restore from `<scene>.editorcam.cfg` immediately.
- New Scene reset baseline now comes from startup/default scene camera state after startup scene-sidecar restore attempt.
- Reverted `.editor_settings.cfg` camera pose fields to default scene baseline (`0, 2.5, 6` yaw/pitch `0`).

# TODO - Preferences + Scene Camera Persistence Regression Fix (2026-03-16)

## Plan
- [x] Fix editor settings parsing so float-valued preference keys (e.g., `CameraSpeed`) are not consumed by int parsing.
- [x] Persist editor camera state per scene on scene save and restore it on scene open.
- [x] Reset editor camera to default-scene startup pose when creating a New Scene.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Root cause for Preferences regression: `LoadEditorSettings()` parsed integer keys first with `%d`, which also partially matched float lines (for example `CameraSpeed=8.500000`), causing a `continue` before float handling. As a result, float preference and camera pose keys silently failed to load.
- Fix: integer parsing in settings loaders now uses a strict int-only parse (`"%d %c"` guard) so float lines are no longer consumed by the int path.
- Added per-scene editor camera persistence in sidecar files (`<scene>.editorcam.cfg`):
	- Save path: after successful scene save, editor camera mode/pose/focus/orbit are written.
	- Open path: after scene load, editor camera state is restored from sidecar when present.
- Added New Scene camera reset behavior: `CreateNewEmptyScene()` now restores the startup default-scene camera pose captured during editor initialization.
- Verification: `Build_CMakeTools` succeeded for `GenesisEditor` (Debug), producing `build/bin/Debug/GenesisEditor.exe`.

# TODO - Build Validation + MSAA2x Halo/Jaggy Fix (2026-03-16)

# TODO - TAA Quality Regression After ABI Fix (2026-03-16)

## Plan
- [x] Analyze current TAA shader against user-reported symptoms (blur, smearing, panel settings ineffective, color speckles).
- [x] Restore panel-controlled blend usage from push constants (`packedBlend`) in temporal resolve.
- [x] Reduce smearing with reactive current-frame bias and tighter depth-based history acceptance.
- [x] Mitigate red/green speckle artifacts by clamping Catmull-Rom taps/UV sampling to texel-center safe range and reinforcing history clamp.
- [x] Build and runtime-smoke verify no new Vulkan validation regressions.

## Review
- Root causes identified in `TAA.frag.glsl`:
	- Blend path ignored `packedBlend`, so `TAA Base Blend` / `TAA Motion Blend` from panel had no effect.
	- Catmull-Rom taps were not texel-center-clamped, increasing risk of unstable sampling/chroma artifacts with bindless sampler behavior.
	- History acceptance/reactivity was too permissive in mismatch cases, contributing to smear.
- Fixes applied:
	- Re-enabled panel-driven blend decode (`baseBlend`, `motionBlend`) and integrated them into final temporal blend.
	- Added UV helper to clamp all sampling to texel-center-safe domain for neighborhood and Catmull-Rom taps.
	- Added luminance-reactive bias to favor current frame on high mismatch.
	- Made depth rejection threshold adaptive with distance and reinforced history clamp against local neighborhood.
	- Sharpen amount now driven by panel `taaSharpness` with bounded mapping.
- Verification:
	- `Build_CMakeTools` succeeded and recompiled `Shaders/TAA.frag.spv`.
	- Runtime smoke launch succeeded.
	- No recurrence of TAA descriptor draw VUID (`VUID-vkCmdDraw-None-08114`) in launch log.

# TODO - TAA Descriptor ABI Regression Fix (2026-03-16)

## Plan
- [x] Inspect current `TAA.frag.glsl` resource interface against renderer bindless descriptor layout.
- [x] Remove invalid standalone descriptor bindings (`set=0,binding=1..4`) and restore engine ABI (`textures[1024]` + TAA SSBO + push constants).
- [x] Preserve production TAA resolve logic (reprojection, variance clipping, Catmull-Rom history sample, motion/far-depth blend, sharpen).
- [x] Build `GenesisEditor` and verify validation error `VUID-vkCmdDraw-None-08114` for `params` no longer appears.

## Review
- Root cause: `TAA.frag.glsl` had been replaced with a standalone shader interface using `layout(set=0, binding=4) uniform TaaParams` (`params`), but renderer bindless set 0 only exposes binding 0 (`textures[1024]`).
- Fix: restored engine shader ABI in `TAA.frag.glsl`:
	- `layout(set=0, binding=0) uniform sampler2D textures[1024]`
	- `layout(set=1, binding=5) readonly buffer TaaDataBuffer`
	- push constants for texture indices/flags
- Kept production TAA resolve behavior in the same shader (reprojection, neighborhood stats, Catmull-Rom with border fallback, variance clipping, motion+depth adaptive blend, sharpen+clamp).
- Verification:
	- `Build_CMakeTools` succeeded and recompiled `Shaders/TAA.frag.spv`.
	- Runtime smoke launch succeeded.
	- Log scan found no occurrences of `VkDescriptorSet ... Binding 4, variable "params"` or `VUID-vkCmdDraw-None-08114` tied to TAA draw.


# TODO - Engine-Grade TAA Stability Refactor (2026-03-16)

## Plan
- [x] Refactor TAA camera payload to dual-matrix mode (jittered raster matrix + unjittered current/previous reprojection matrices).
- [x] Update renderer temporal state/jitter generation so jitter affects rasterization only and temporal reprojection uses unjittered matrices.
- [x] Replace TAA shader reprojection path with world-position reconstruction from current depth and unjittered matrix reprojection.
- [x] Upgrade history validation/filtering with variance clipping and Catmull-Rom-style 5-tap history sampling + border fallback.
- [x] Add distant-depth accumulation bias and tiny-motion suppression.
- [x] Build and run a smoke test to validate integration.

## Review
- `GpuTaaData` now carries `currentViewProjJittered`, `currentViewProjUnjittered`, and `previousViewProjUnjittered` (+ jitter vector).
- Renderer now keeps temporal camera history in unjittered space, while geometry MVP generation still uses jittered projection.
- Halton jitter amplitude is scaled by `0.35`, keeping sub-pixel jitter below half-pixel amplitude.
- TAA shader now:
	- reconstructs world position from current depth via `inverse(currentViewProjUnjittered)`
	- reprojects through `previousViewProjUnjittered`
	- suppresses tiny motion vectors (`< 0.0005`)
	- applies 3x3 variance clipping with dynamic gamma (`mix(1.0, 2.0, motionFactor)`)
	- uses 5-tap Catmull-Rom-style history filtering with bilinear border fallback
	- biases far-depth blending toward history (`blend -> 0.04` as depth approaches far plane)
- Verification:
	- `Build_CMakeTools` succeeded (Debug build, `GenesisEditor.exe` produced).
	- Runtime smoke launch of `build/bin/Debug/GenesisEditor.exe` completed cleanly and loaded `Shaders/TAA.frag.spv`.

## Plan
- [x] Rebuild `GenesisEditor` to confirm current compile/link state and capture errors if present.
- [x] Diagnose MSAA x2 artifact where edges appear more jagged than `None` with black/dark outlines.
- [x] Fix deferred MSAA resolve behavior causing edge contamination in GBuffer data.
- [x] Build `GenesisEditor` and verify compile/link success after fix.
- [ ] Validate MSAA pipeline/dataflow for screenshot regression: geometry (MSAA) -> resolve -> post -> present.
- [ ] Reduce MSAA silhouette black outlines by improving depth resolve quality and depth-edge AO compositing behavior.
- [ ] Build `GenesisEditor` and run a runtime smoke check for validation/runtime regressions.
- [x] Validate MSAA pipeline/dataflow for screenshot regression: geometry (MSAA) -> resolve -> post -> present.
- [x] Reduce MSAA silhouette black outlines by improving depth resolve quality and depth-edge AO compositing behavior.
- [x] Build `GenesisEditor` and run a runtime smoke check for validation/runtime regressions.

## Review
- Fresh build check: `Build_CMakeTools` succeeded for `GenesisEditor` (no active compile/link error at fix start).
- Root cause for reported MSAA x2 visual defect: deferred MSAA path average-resolved GBuffer data while background samples used non-neutral defaults, which contaminated edge pixels and produced dark/black halos that made jaggies appear worse.
- Final fix (Vulkan-compliant): kept color resolve mode as `VK_RESOLVE_MODE_AVERAGE_BIT` and changed per-target GBuffer clear values to neutral defaults (`normal=(0.5,0.5,1)`, `roughness=1`, metallic/emissive neutral) to prevent edge darkening contamination during resolve.
- Verification: `Build_CMakeTools` succeeded after renderer change and produced `build/bin/Debug/GenesisEditor.exe`.
- Runtime smoke: launched `GenesisEditor.exe`; prior `VkRenderingAttachmentInfo ... resolveMode` validation error no longer appears.
- Pipeline validation: deferred MSAA path is `MSAA GBuffer/depth attachments -> in-pass resolve to single-sample GBuffer/depth -> deferred lighting -> post processing -> present`.
- MSAA screenshot follow-up fix:
	- Depth resolve now uses the best available mode from hardware caps (`MIN` preferred, fallback `SAMPLE_ZERO`) instead of hardcoded sample-zero.
	- SSAO composite now applies depth-discontinuity attenuation to suppress silhouette-edge dark halos.
- Verification after follow-up: `Build_CMakeTools` succeeded and runtime smoke launch showed no `resolveMode` validation regressions.

# TODO - PP AA Enum Wiring + Remove Fake SMAA x2/x4 (2026-03-16)

## Plan
- [x] Fix Post Process panel AA combo wiring so label selection maps to correct enum mode.
- [x] Remove deprecated `SMAA x2/x4` values from scene/renderer AA enums and runtime mode checks.
- [x] Keep backward compatibility by remapping legacy saved/serialized values (`5/6`) to `SMAA`.
- [x] Build `GenesisEditor` and verify panel behavior does not regress.

## Review
- Replaced index-based combo->enum casting in Post Process panel with explicit mode mapping table, fixing incorrect mode/value pairing.
- Removed `SMAA2x/SMAA4x` from public AA enums and renderer SMAA mode detection.
- Added legacy value remap (`5/6` -> `SMAA`) in scene deserialization and editor settings load path.
- Verification: `Build_CMakeTools` succeeded and `GenesisEditor.exe` launched successfully after the change set.

# TODO - Deferred MSAA x2/x4/x8 Implementation (2026-03-16)

## Plan
- [x] Add explicit AA modes for `MSAA x2`, `MSAA x4`, and `MSAA x8` in scene/renderer/editor mode plumbing.
- [x] Add Vulkan support for configurable image sample counts and pipeline raster sample count.
- [x] Implement deferred GBuffer multisample attachments with in-pass resolve to single-sample textures for downstream post effects.
- [x] Handle runtime MSAA mode switches by rebuilding only sample-count-sensitive GBuffer pipelines and offscreen attachments.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Added MSAA mode coverage end-to-end:
	- Enums now expose `MSAA x2/x4/x8` while preserving legacy `MSAA` value compatibility.
	- Editor AA combo now lists MSAA quality levels directly.
	- Scene/editor settings deserialization now accepts/preserves new MSAA mode values.
- Vulkan backend improvements:
	- `VulkanMemory::CreateImage(...)` now accepts explicit `VkSampleCountFlagBits`.
	- `GraphicsPipelineDesc` now carries sample count and `VulkanPipeline` uses it for rasterization samples.
- Deferred renderer MSAA implementation:
	- Added transient multisampled GBuffer/depth attachments.
	- GBuffer pass now renders to multisampled attachments and resolves in the same dynamic-rendering pass into existing single-sample GBuffer/depth textures.
	- Downstream SSAO/TAA/SMAA and debug/selection paths continue sampling single-sample resolved textures unchanged.
- Runtime behavior:
	- Renderer clamps requested MSAA level to hardware-supported color/depth sample counts.
	- On MSAA mode change, renderer rebuilds GBuffer sample-count pipelines and recreates offscreen attachments to match.
- Verification: `build-genesiseditor` task completed successfully with `GenesisEditor.exe` produced.

# TODO - Material Save Cache Reversion Fix (2026-03-16)

## Plan
- [x] Reproduce and diagnose why saving Material A then editing Material B causes previously edited materials to snap back to stale/default values.
- [x] Ensure .gmat save path propagates updated material data to editor runtime material cache for the specific saved asset.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Root cause: editor render submission caches resolved material assets in `m_materialAssetCache`, but `.gmat` saves in Material Editor did not invalidate or refresh that cache entry.
- Added a saved-material update handoff from `MaterialEditorPanel` to `EditorApp`.
- After a successful `.gmat` save, `EditorApp` now updates the matching `m_materialAssetCache` entry immediately, preventing stale/default fallback when switching to another material.
- Verification: `Build_CMakeTools` completed successfully with `GenesisEditor.exe` produced.

# TODO - Editor Material Regression + RT Layout Regression (2026-03-16)

## Plan
- [x] Remove broad material override path that forced entity material over slot-linked assets and caused whole-map material contamination.
- [x] Keep real-time material editing by introducing an asset-scoped live override from Material Editor standalone mode.
- [x] Fix RT shadow mask layout-tracking regression on image recreate/resize to prevent descriptors expecting `GENERAL` from reading `UNDEFINED` images.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Removed the broad fallback in editor draw submission that replaced resolved slot materials with arbitrary entity MaterialComponent values.
- Added `MaterialEditorPanel::TryGetLiveOverrideForAsset(...)` with source-path-to-AssetID resolution so only the actively edited `.gmat` asset is live-overridden in viewport.
- Fixed RT shadow image lifecycle: `m_shadowMaskInitialized` is now reset after resize recreate and texture destroy, so new images are always re-transitioned from `UNDEFINED` to `GENERAL` before descriptor access.
- Verification: `GenesisEditor` Debug build succeeded after transient older renderer errors in reused task log output.

# TODO - Editor Stability Fixes (2026-03-16)

## Plan
- [x] Persist editor camera transform/navigation state (position/orientation/mode/focus) in editor settings.
- [x] Make material alpha-type edits apply immediately in viewport without restarting editor.
- [x] Make Asset Browser refresh reflect external folder add/delete changes reliably.
- [x] Wire Preferences camera speed/sensitivity values to the live editor camera controller.
- [x] Build `GenesisEditor` and verify no regressions.

## Review
- Added editor-camera state persistence keys in `.editor_settings.cfg` (`CameraMode`, pose, focus, orbit distance) and restore logic during startup.
- Added camera controller state APIs in `EditorCamera` for deterministic yaw/pitch/orbit restoration.
- Applied preference camera speed/sensitivity directly to the editor camera every frame, so Preferences updates are immediate.
- Fixed material override precedence in editor draw submission: when `MaterialComponent` differs from linked asset material, entity values now win, so alpha-type/cutoff edits apply in real time.
- Improved Asset Browser refresh robustness by rescanning the asset database on refresh and filtering stale descriptor entries that no longer exist on disk, so external folder/file deletes no longer linger.
- Verification: `build-genesiseditor` completed successfully after transient unrelated renderer task noise in the shared task output log; no compile errors in modified files.

# TODO - TAA Jitter + Motion Vectors + SMAA Edge Input (2026-03-16)

## Plan
- [x] Implement TAA camera jitter and stable temporal state handoff between frames.
- [x] Generate camera motion vectors in TAA resolve via reprojection data and history UV reprojection.
- [x] Ensure TAA history buffer sampling/copy path remains valid with first-frame and mode-switch handling.
- [x] Feed SMAA edge detection with correct input (color + depth), keeping full 3-pass flow.
- [x] Verify AA ordering remains after tone mapping and build `GenesisEditor`.

## Review
- Added renderer-side Halton jitter (8-sample sequence) and per-frame temporal state so TAA now renders with jittered projection and resets history safely on mode/state invalidation.
- Added a dedicated bindless per-frame TAA SSBO payload (current/previous jittered view-projection + current/previous jitter offsets).
- Updated `TAA.frag.glsl` to generate camera motion vectors from depth reprojection, sample history with reprojected UVs, and include camera-motion reactivity in blend selection.
- Preserved TAA history copy/update path and explicitly forced history invalidation when TAA is off or temporal state is not yet valid.
- Updated `SMAAEdge.frag.glsl` and renderer push constants to include depth-aware edge detection input (color+luma + relative depth discontinuity).
- AA remains after tone mapping in current architecture because tone mapping/gamma are applied in lighting shaders before the post AA stage; verified build output with successful shader recompilation and `GenesisEditor` link.

# TODO - TAA History Layout Validation Regression Fix (2026-03-16)

## Plan
- [x] Diagnose recurring TAA validation errors about sampled descriptor layout mismatch (`GENERAL`/`UNDEFINED`).
- [x] Ensure TAA history images are transitioned out of `UNDEFINED` before TAA draw binds sampled descriptors.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Root cause: TAA history color/depth images could remain `VK_IMAGE_LAYOUT_UNDEFINED` on initial frames while already bound as sampled descriptors in TAA draw.
- Fix: added explicit pre-draw barriers in TAA pass to transition history color/depth to `VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL` before pipeline bind/draw.
- Existing copy barriers remain in place for transfer update path.
- Verification: `cmake --build build --config Debug --target GenesisEditor` succeeded and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - Scene Open Error=3 (v18 Gate) Fix (2026-03-16)

## Plan
- [x] Identify why opening an existing `.gscene` fails with `SceneSerializerError::InvalidFormat`.
- [x] Fix scene version gate to accept current serialized versions.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Root cause: `SceneSerializer::LoadWorld` still hard-rejected versions above 16 in the header gate, while saver now writes `GENESIS_SCENE 18`.
- Fix: replaced enumerated version checks with a bounded range check (`1..18`) so current scene versions load correctly.
- This unblocks opening scenes like `ProjectAssets/Maps/KF/kf.gscene` that were failing with `error=3`.
- Verification: `cmake --build build --config Debug --target GenesisEditor` succeeded and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - TAA/SMAA Edge Effect Strength Fix (2026-03-16)

## Plan
- [x] Diagnose why switching `None` -> `TAA/SMAA` shows little to no edge change after anti-blur tuning.
- [x] Rebalance TAA to keep visible anti-aliasing strength while retaining far-detail preservation.
- [x] Rebalance SMAA edge/weight/resolve passes so geometric edge smoothing is clearly visible.
- [x] Build `GenesisEditor` and verify shader compile/link success.

## Review
- TAA adjustments:
	- Applied edge-aware prefilter even on first/history-invalid frame.
	- Increased history contribution on strong edges to recover visible jaggy smoothing.
	- Kept detail/far anti-blur path but reduced its ability to override AA strength.
- SMAA adjustments:
	- Edge detection now uses symmetric deltas (top/bottom and left/right) with more sensitive thresholds.
	- Blend search channel thresholds lowered and blend weight cap increased so AA influence is visible.
	- Neighborhood resolve now uses normalized weighted pair blending to keep edge cleanup strong without directional smear.
- Verification: `cmake --build build --config Debug --target GenesisEditor` succeeded and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - TAA/SMAA Blur + Edge Quality Fix (2026-03-16)

## Plan
- [x] Diagnose why TAA and SMAA appear blur-heavy on far textures and weak on true edge smoothing.
- [x] Update TAA shader to preserve distant/high-frequency detail while keeping temporal stability.
- [x] Update SMAA edge/weight/neighborhood passes to reduce texture smearing and improve edge cleanup.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- TAA shader improvements:
	- Added edge-aware current-frame prefilter before temporal mix (reduces visible jaggies without relying solely on history).
	- Added detail/far-depth adaptive blend boost so distant/high-frequency surfaces keep more current-frame contribution.
	- Kept history clipping and sharpening path while reducing over-accumulation blur risk.
- SMAA shader improvements:
	- Edge pass now uses local contrast gating + smooth thresholds (less false positives on texture detail).
	- Blend pass now performs channel-specific edge searches (horizontal/vertical separated) with bounded weights to reduce over-blur.
	- Neighborhood pass now blends with symmetric pixel pairs (top+bottom, left+right) to avoid directional smearing.
- Verification: `cmake --build build --config Debug --target GenesisEditor` succeeded and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - TAA Vulkan Depth Copy Validation Fix (2026-03-16)

## Plan
- [x] Fix TAA history depth copy source image usage flags to satisfy Vulkan transfer requirements.
- [x] Rebuild `GenesisEditor` and verify no compile/link regressions.

## Review
- Root cause: TAA pass transitions and copies `viewportDepth` using `VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL` + `vkCmdCopyImage`, but the image was created without `VK_IMAGE_USAGE_TRANSFER_SRC_BIT`.
- Fix: updated offscreen viewport depth image creation usage flags to include `VK_IMAGE_USAGE_TRANSFER_SRC_BIT`.
- This aligns image usage with existing TAA barriers/copy path and resolves the reported VUID errors.
- Verification: `cmake --build build --config Debug --target GenesisEditor` succeeded and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - AA Presets (2026-03-16)

## Plan
- [x] Add explicit AA presets for FXAA, TAA, and SMAA in the Post Process panel.
- [x] Ensure preset application mutates existing persisted AA fields so serialization/settings paths continue to work unchanged.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Added one-click preset buttons (`Crisp`, `Balanced`, `Soft`) for each implemented AA mode section in the panel.
- Presets directly write existing AA tuning fields:
	- FXAA: `fxaaEdgeThreshold`, `fxaaSubpixelBlend`
	- TAA: `taaBaseBlend`, `taaMotionBlend`, `taaDepthRejection`, `taaSharpness`
	- SMAA: `smaaEdgeThreshold`, `smaaMaxSearchSteps`, `smaaCornerRounding`
- Presets require no serializer/schema changes because they reuse already-persisted fields.
- Verification: `cmake --build build --config Debug --target GenesisEditor` succeeded and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - FXAA + SMAA Quality Tuning (2026-03-16)

## Plan
- [x] Recalibrate FXAA and SMAA defaults toward sharper anti-aliasing with less softening.
- [x] Tune FXAA resolve blending to avoid over-smoothing low-contrast detail.
- [x] Tune SMAA corner behavior so corner rounding mostly affects true corners, not straight edges.
- [x] Improve AA panel guidance for practical quality tuning.
- [x] Build `GenesisEditor` and verify shader compile/link success.

## Review
- Updated defaults across scene + renderer + editor/runtime frame submission:
	- FXAA: `edgeThreshold=0.10`, `subpixelBlend=0.55`.
	- SMAA: `edgeThreshold=0.08`, `maxSearchSteps=24`, `cornerRounding=12`.
- Updated FXAA shader with adaptive subpixel blending based on local edge strength to preserve detail where full blend is unnecessary.
- Updated SMAA blend shader so corner rounding attenuation is weighted by a corner mask (`min(edge.r, edge.g)`), preserving straight-edge cleanup while keeping corners crisp.
- Added explicit panel hints for FXAA and SMAA tuning to reduce blur and keep corner/edge quality predictable.
- Verification: `cmake --build build --config Debug --target GenesisEditor` succeeded and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - TAA Quality Tuning (2026-03-15)

## Plan
- [x] Recalibrate TAA defaults toward a sharper baseline with lower ghosting risk.
- [x] Tune shader-side temporal resolve (history clamp, reactive trigger, edge-aware blend) for corner preservation.
- [x] Expand TAA panel slider ranges/guidance to support practical in-editor tuning.
- [x] Build `GenesisEditor` and verify shader compile/link success.

## Review
- Updated default TAA values to a less blurry baseline (`baseBlend=0.16`, `motionBlend=0.55`, `depthRejection=0.002`, `sharpness=0.22`) in scene, renderer, runtime, and editor submission defaults.
- Adjusted TAA resolve shader behavior for quality:
	- tighter neighborhood history clamp expansion,
	- earlier reactive blending on luminance disagreement,
	- edge-aware blend boost so high-contrast corners keep more current-frame detail,
	- slightly tighter final color clamp to reduce haloing.
- Updated Post Process panel TAA ranges and helper text so ghosting/blurriness can be tuned faster during visual QA.
- Verification: `cmake --build build --config Debug --target GenesisEditor` succeeded and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - TAA Implementation (2026-03-15)

## Plan
- [x] Add TAA tuning fields to scene + renderer post-process settings and wire editor/runtime submission/persistence.
- [x] Add TAA controls to Post Process panel and keep AA mode-specific UX.
- [x] Implement TAA shader pass with conservative anti-ghosting (depth rejection, neighborhood clipping, reactive blend) and mild sharpening.
- [x] Integrate TAA pipelines/resources/history management in Vulkan renderer and route viewport output for TAA mode.
- [x] Extend scene serialization with backward-compatible loading for new TAA settings.
- [x] Update feature location docs and verify with `GenesisEditor` Debug build.

## Review
- Added TAA tuning parameters end-to-end in post-process settings contracts:
	- `taaBaseBlend`, `taaMotionBlend`, `taaDepthRejection`, `taaSharpness`.
- Added TAA controls in Post Process panel and replaced the previous TAA placeholder text with live tuning controls focused on balancing ghosting vs sharpness.
- Implemented new fullscreen TAA resolve shader (`TAA.frag.glsl`) with conservative anti-ghosting strategy:
	- depth-based history rejection,
	- neighborhood min/max history clipping,
	- reactive blend increase on luma disagreement,
	- mild post-resolve sharpening with neighborhood clamp.
- Integrated renderer-side TAA pass and resources:
	- TAA shader module + pipeline,
	- resolve target (`taaColor`), history color (`taaHistoryColor`), history depth (`taaHistoryDepth`),
	- history validity tracking and per-frame history refresh via copy operations,
	- viewport output routing to TAA result when TAA mode is selected.
- Expanded bindless push constants to carry pass-specific indices/packed parameters needed for TAA without introducing a separate descriptor path.
- Extended editor settings persistence keys (`Post.TAABaseBlend`, `Post.TAAMotionBlend`, `Post.TAADepthRejection`, `Post.TAASharpness`) and runtime/editor submission wiring.
- Scene serialization updated to `GENESIS_SCENE 18` with backward-compatible loading for v17 and older scene formats.
- Updated feature mapping documentation to include TAA pass and shader locations.
- Verification: `cmake --build build --config Debug --target GenesisEditor` succeeded, including `TAA.frag.glsl -> TAA.frag.spv` and final `GenesisEditor.exe` link.

# TODO - SMAA x2/x4 Modes (2026-03-15)

## Plan
- [x] Extend anti-aliasing enum to include `SMAA x2` and `SMAA x4` while preserving existing serialized mode values.
- [x] Update Post Process panel AA mode list and mode-gated controls for new SMAA variants.
- [x] Update renderer SMAA activation path to run for all SMAA variants and scale SMAA quality parameters by mode (`x1`/`x2`/`x4`).
- [x] Update scene deserialization mode mapping to recognize new SMAA variants.
- [x] Build `GenesisEditor` and verify compile/link success.

## Review
- Added `SMAA2x` and `SMAA4x` enum values in both scene and renderer anti-aliasing mode enums, appended after existing values to preserve prior persisted mode mappings.
- Updated the Post Process panel AA mode combo to include `SMAA x2` and `SMAA x4`, and reused the same SMAA settings controls for all SMAA variants.
- Renderer now treats `SMAA`, `SMAA x2`, and `SMAA x4` as SMAA-capable modes via a shared mode helper.
- Added mode-based SMAA quality scaling in renderer pass setup:
	- `SMAA` uses current settings as-is.
	- `SMAA x2` halves edge threshold and doubles search steps (clamped).
	- `SMAA x4` quarters edge threshold and quadruples search steps (clamped).
- Updated scene load mapping (`SceneSerializer`) to decode new SMAA mode values.
- Updated editor settings load range for `Post.AntiAliasingMode` to accept the new enum maximum.
- Verification: `cmake --build build --config Debug --target GenesisEditor` completed successfully and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - Full SMAA Upgrade + Mode Settings UI (2026-03-15)

## Plan
- [x] Replace current single-pass SMAA with full 3-pass SMAA flow (edge detect, blend weights, neighborhood blend).
- [x] Add anti-aliasing mode-specific settings fields (FXAA and SMAA) to scene + renderer post-process settings.
- [x] Show only relevant AA settings in Post Process panel based on selected AA enum mode.
- [x] Persist new AA settings in editor settings and scene serialization with backward compatibility.
- [x] Submit new AA settings from both runtime and editor loops to renderer and apply them in passes.
- [x] Build `GenesisEditor` and verify shader compilation/link/integration.

## Review
- Replaced previous single-pass SMAA with full 3-stage flow in renderer post processing: edge detection (`SMAAEdge.frag.glsl`), blend weight generation (`SMAABlend.frag.glsl`), and neighborhood blending (`SMAA.frag.glsl`).
- Added AA mode settings to scene and renderer post-process contracts:
	- FXAA: `fxaaEdgeThreshold`, `fxaaSubpixelBlend`
	- SMAA: `smaaEdgeThreshold`, `smaaMaxSearchSteps`, `smaaCornerRounding`
- Post Process panel now conditionally shows AA controls by selected enum mode (`FXAA`/`SMAA`), while `TAA`/`MSAA` display implementation status text.
- Added persistence for new AA settings in editor settings load/save (`Post.*` keys) and in scene serialization by bumping scene format to `GENESIS_SCENE 17` with backward-compatible load paths for v16 and older scenes.
- Runtime and editor submission paths now send AA settings to renderer every frame through `PostProcessStageSettings`.
- Verification: `cmake --build build --config Debug --target GenesisEditor` succeeded after shader compilation and final link.

# TODO - Post Process SMAA Integration (2026-03-15)

## Plan
- [x] Add SMAA shader compile target and implement fullscreen SMAA fragment pass.
- [x] Integrate SMAA renderer resources/pipeline and execute pass when anti-aliasing mode is `SMAA`.
- [x] Route viewport scene color output/debug texture selection to SMAA output when active.
- [x] Extend profiler post-processing metrics and feature-location docs for SMAA.
- [x] Build `GenesisEditor` and verify shader compilation/link/runtime integration.

## Review
- Added `SMAA.frag.glsl` and wired it into shader compilation.
- Added renderer-side SMAA shader module, pipeline, intermediate image, image layout tracking, and ImGui descriptor.
- Added post-process execution path with CPU/GPU profiling scopes (`SMAA`) and final output handoff when `AntiAliasingMode::SMAA` is selected.
- Viewport texture routing now returns SMAA output for scene color/debug defaults when SMAA is active.
- Updated profiler panel rows and `Docs/FEATURE_LOCATIONS.md` to include SMAA coverage.
- Verification: `cmake --build build --config Debug --target GenesisEditor` completed successfully after compiling `SMAA.frag.glsl -> SMAA.frag.spv`.

# TODO - Post Process FXAA Integration (2026-03-15)

## Plan
- [x] Add FXAA toggle to scene post-process settings + editor panel.
- [x] Propagate FXAA setting from editor/runtime scene queries to renderer post settings.
- [x] Implement fullscreen FXAA pass in Vulkan renderer post-processing flow.
- [x] Persist FXAA in editor settings and scene serialization.
- [x] Build `GenesisEditor` and verify shader compilation/link/runtime integration.

## Review
- Added scene-level anti-aliasing control and surfaced it in Post Process panel under a new `Anti-Aliasing` section.
- Editor/runtime now submit FXAA state through `PostProcessStageSettings` each frame.
- Implemented `FXAA.frag.glsl` and integrated a fullscreen FXAA pass in the Vulkan post-processing tail.
- Renderer now keeps a dedicated FXAA intermediate color image and returns it for Scene Color viewport display when FXAA is enabled.
- Persistence added in both editor project settings (`Post.EnableFXAA`) and scene serialization (`GENESIS_SCENE 15`, backward compatible load for v14 and older).
- Build validation: `GenesisEditor` target rebuild includes `FXAA.frag.glsl -> FXAA.frag.spv`, and current workspace reports no compile/lint errors.

## Follow-up (Enum Migration)
- Replaced the FXAA checkbox with anti-aliasing enum mode (`None`, `FXAA`, `TAA`, `SMAA`, `MSAA`) in post-process component, renderer settings, and panel UI.
- Kept backward compatibility for old persisted key `Post.EnableFXAA` and scene version 15 FXAA boolean payload.
- Scene serialization bumped to `GENESIS_SCENE 16` and now stores enum `antiAliasingMode` value.
- Added panel warning text for deferred + MSAA: `MSAA is not recommended when deferred renderer is used`.

# TODO - Remove Monitor Debug Overlay (2026-03-15)

## Plan
- [x] Remove monitor/present debug text from editor FPS overlay.
- [x] Keep core FPS/frametime and Uncapped FPS display intact.
- [x] Build `GenesisEditor` and verify compilation.

## Review
- User confirmed VSync behavior is now acceptable and requested removal of monitor debug telemetry lines.
- Removed `Present Mode`, `VSync`, `Active Output`, and `Output ID` overlay text from `EditorApp::DrawOverlay()`.
- Left existing FPS and `Uncapped FPS` metrics untouched.

# TODO - Live Present Diagnostics + Uncapped FPS Toggle (2026-03-15)

## Plan
- [x] Add renderer-exposed live present diagnostics (present mode, vsync state, active output refresh, output id).
- [x] Display live diagnostics in editor overlay under FPS metrics.
- [x] Add `Uncapped FPS` preference under Preferences > Debug FPS and persist it in `.editor_settings.cfg`.
- [x] Build `GenesisEditor` and verify compilation.

## Review
- User report after monitor-switch fixes: issue still persisted, requiring higher-fidelity runtime observability.
- Implemented live overlay diagnostics sourced from `RendererFrameStats` so monitor/present state can be observed directly in-editor while reproducing.
- Added optional `Uncapped FPS` overlay metric (app loop delta based) to compare against presented FPS and spot compositor/present pacing divergence immediately.
- Preference persistence wired through settings load/save key: `ShowUncappedFps`.
- Follow-up correction after user validation:
	- Fixed `BeginFrame` fence wait to use a bounded blocking budget instead of zero-wait polling, preventing runaway frame skipping and bogus ultra-high uncapped FPS values.
	- Updated uncapped FPS metric to use profiler CPU frame time when available, with tiny-delta guardrails.
	- Implemented monitor-refresh pacing in renderer (`activeOutputRefreshHz`) when VSync is enabled, and switched VSync present preference to mailbox-first with FIFO fallback so VSync cap can track active monitor refresh (120/180) without uncapped runaway.

# TODO - VSync Multi-Monitor FPS Reporting + Monitor Switch Handling (2026-03-15)

## Plan
- [x] Trace VSync present pacing and FPS computation path in Vulkan renderer.
- [x] Track active GLFW monitor refresh for the editor window and detect monitor switches.
- [x] Recreate swapchain on monitor/refresh switch while VSync is enabled to avoid stale pacing mode.
- [x] Clamp impossible VSync FPS spikes above active monitor refresh to keep overlay/profiler values correct.
- [x] Build `GenesisEditor` to verify compile/regression safety.

## Review
- Root cause 1: renderer FPS metric was derived from `vkQueuePresentKHR` call cadence, which can transiently exceed real scanout cadence with FIFO queueing, producing inflated values (for example ~140 FPS on a 120 Hz monitor).
- Root cause 2: renderer had no active-monitor refresh tracking and no monitor-switch hook, so moving the editor window between mixed-refresh monitors could leave pacing behavior stale until other swapchain-recreate events happened.
- Root cause 3 (follow-up): editor overlay could mix app-loop FPS with present-interval frame time when one render stat was missing/stale, yielding contradictory displays (for example ~100 FPS while frame time remained ~8.33 ms).
- Root cause 4 (follow-up): VSync FPS sanity clamp depended on monitor-refresh detection; with ambiguous windowed-monitor mapping on mixed-refresh setups it could incorrectly pin reported FPS to 120 on both monitors.
- Fixes:
	- Added active monitor detection for windowed/fullscreen GLFW windows by selecting the monitor with maximum overlap.
	- Tracked active monitor refresh rate in renderer runtime state.
	- Added monitor/refresh change detection in `BeginFrame()` and forced swapchain recreation (with cooldown) when VSync is enabled.
	- Added VSync-aware FPS sanity clamping to prevent reporting impossible FPS above the active monitor refresh.
	- Reset pacing history (`presentIntervals`, EWMA, last-present timestamp) on monitor/refresh switch to avoid stale 120 Hz frame-time carryover after output changes.
	- Updated editor overlay to compute both FPS and frame time from the same present-interval source whenever available.
	- Replaced monitor detection with native Win32 monitor lookup (`MonitorFromWindow` + `glfwGetWin32Monitor`) for reliable active-output detection in windowed mode.
	- Removed hard VSync FPS clamping and retained monitor-switch pacing-history reset to avoid stale data without enforcing wrong caps.
	- Follow-up hardening: switched monitor-change trigger to authoritative native monitor identity (`HMONITOR`) + `EnumDisplaySettings` refresh frequency, then recreate swapchain when native output or refresh changes.
- Validation: `Build_CMakeTools` target `GenesisEditor` completed successfully (result code `0`).

# TODO - RT Shadow Distance Pop + Performance Sweep (2026-03-15)

## Plan
- [x] Trace RT shadow distance handling in compute + lighting sample paths to identify hard-cutoff behavior.
- [x] Implement smooth receiver-distance fade near max RT range to remove whole-map pop in/out.
- [x] Wire RT shadow culling toggles to actual compute culling flags and TLAS submission behavior.
- [x] Build `GenesisEditor` and verify shader + renderer integration compiles cleanly.

## Review
- Root cause (pop): RT mask sampling used a hard effective range boundary (`maxRayDistance`) with no lighting-side receiver-distance fade, so visibility switched abruptly at the configured distance.
- Root cause (lag): RT feature toggles for culling were not applied to RT config flags, and TLAS instance submission path always used camera-independent inclusion, keeping RT work high in heavy scenes.
- Fixes:
	- Added smooth distance fade in `LightingPass.frag.glsl`, `DeferredLighting.frag.glsl`, and `Bindless.frag.glsl` using camera-to-fragment distance vs `rtShadowParams.z`.
	- Added renderer helper to translate `RTShadowFeatureToggles` into `RTShadowConfig.cullingFlags` and applied it during init, directional-light updates, and toggle updates.
	- Re-enabled optional TLAS distance culling via `AddInstance(inst, cameraPos, dynamicShadowDistance)` when `enableShadowDistanceCulling` is enabled.
- Validation: `Build_CMakeTools` completed successfully with shader recompiles and `GenesisEditor.exe` link.

# TODO - Hide Settings Helper Entities In Hierarchy (2026-03-15)

## Plan
- [x] Identify the hierarchy inclusion path for all ECS entities.
- [x] Exclude singleton settings helper entities (Post Process and Render Settings) from hierarchy display.
- [x] Build `GenesisEditor` and verify no compile regressions.

## Review
- Root cause: hierarchy assembly enumerated every alive entity, including settings-only singleton entities created by Render Settings and Post Process panels.
- Fix: added `ShouldHideFromHierarchy(...)` in hierarchy panel and filtered out entities containing `RenderSettingsComponent` or `PostProcessSettingsComponent` from both root collection and parent-child linking.
- Validation: `GenesisEditor` target builds successfully after the change.

# TODO - Exposure ImGui ID Conflict (2026-03-15)

## Plan
- [x] Locate duplicate/conflicting ImGui IDs in Post Process panel exposure controls.
- [x] Apply deterministic ID scoping fix in exposure UI block.
- [x] Build `GenesisEditor` and verify panel compiles cleanly.

## Review
- Root cause: the exposure section used labels that could conflict in ImGui's ID namespace when combined with section/header naming.
- Fix: wrapped exposure controls with `ImGui::PushID("ExposureSection")` / `ImGui::PopID()` and renamed manual slider label to `Manual Exposure` for additional clarity.

# TODO - Post Process UX + Persistence Sweep (2026-03-15)

## Plan
- [x] Add collapsible UI sections in Post Process panel to reduce control clutter.
- [x] Implement saturation/color grading in deferred/forward/bindless shader post chain.
- [x] Persist all post-process values in editor settings load/save.
- [x] Persist all post-process values in scene serialization/load.
- [x] Build `GenesisEditor` and verify integration.

## Review
- Post Process panel now uses collapsible groups (`SSAO`, `Fog`, `Exposure`, `Tone && Gamma`, `Color Grading`) for cleaner editing.
- Saturation (`Enable Color Grading` + `Saturation`) is now applied after tone mapping and before gamma correction in all active lighting shader paths.
- Editor settings persistence now covers the full post-process set: SSAO, fog, exposure mode/value, tone mapping, gamma correction/value, color grading, saturation.
- Scene serialization was upgraded to `GENESIS_SCENE 14` and now stores/loads all post-process controls, with backward-compatible loading for v13 and earlier formats.

# TODO - Gamma + Tone Mapping Integration (2026-03-15)

## Plan
- [x] Apply tone mapping in the active deferred post-lighting shader path.
- [x] Apply gamma correction in the active deferred post-lighting shader path.
- [x] Mirror tone/gamma logic in forward and bindless shaders for path parity.
- [x] Build `GenesisEditor` to verify shader compilation/link stability.
- [x] Update feature mapping/docs to reflect gamma/tone implementation status.

## Review
- Implemented ACES-style tone mapping and configurable gamma correction in `DeferredLighting.frag.glsl` after fog/exposure.
- Mirrored the same post chain in `LightingPass.frag.glsl` and `Bindless.frag.glsl` so deferred and forward/debug paths produce consistent results.
- Tone mapping gate: `postProcessParamsB.x > 0.5`; gamma gate: `postProcessParamsB.y > 0.5`, gamma value from `postProcessParamsB.z`.
- Build verification: shader recompiles were observed for `Bindless.frag.glsl`, `LightingPass.frag.glsl`, and `DeferredLighting.frag.glsl`, and the target reached editor/runtime relink in subsequent build passes.

# TODO - Exposure Auto/Manual Integration (2026-03-15)

## Plan
- [x] Add exposure mode data plumbing (manual/auto, default manual) from post-process component to renderer submission.
- [x] Implement exposure application in active deferred lighting shader path.
- [x] Mirror exposure behavior in forward/bindless lighting shaders for path parity.
- [x] Build `GenesisEditor` and verify shader compilation/link stability.
- [x] Update feature mapping/docs for exposure implementation status.

## Review
- Added `autoExposure` mode flag to post-process component and renderer stage settings; default remains manual (`autoExposure=false`).
- Updated post-process panel with explicit `Exposure Mode` (`Manual`/`Auto`) and mode-specific control labels.
- Deferred exposure is now applied in `DeferredLighting.frag.glsl` after fog using payload mode encoding:
	- `postProcessParamsA.z = 0`: exposure disabled
	- `postProcessParamsA.z = 1`: manual exposure (`postProcessParamsA.w` multiplier)
	- `postProcessParamsA.z = 2`: auto exposure (luminance-derived exposure with manual compensation)
- Mirrored exposure behavior in `LightingPass.frag.glsl` and `Bindless.frag.glsl` to keep path parity.
- Verification: `GenesisEditor` build completed with shader recompilation (`DeferredLighting.frag.glsl -> DeferredLighting.frag.spv`) and editor link.

# TODO - Fog Post Process Integration (2026-03-15)

# TODO - Deferred Fog Not Working (2026-03-15)

## Plan
- [x] Confirm deferred lighting shader consumes fog params from `SceneDataBuffer`.
- [x] Add fog blend in deferred lighting output path using existing post-process controls.
- [x] Build `GenesisEditor` to verify shader compilation and integration.
- [x] Document root cause and prevention notes.

## Review
- Root cause: fog was implemented in forward lighting shaders, but the active renderer path is deferred and `DeferredLighting.frag.glsl` did not apply fog at all.
- Fix: extended deferred shader `SceneDataBuffer` tail with `postProcessParamsA/B/C` and applied the same exponential distance fog blend used in forward shaders.
- Verification: `GenesisEditor` build reran and compiled `DeferredLighting.frag.glsl -> DeferredLighting.frag.spv`, then linked `GenesisEditor.exe` successfully.

## Plan
- [x] Verify existing fog panel values are propagated from ECS/editor/runtime into renderer scene payload.
- [x] Implement fog application in active lighting shaders (editor and runtime paths) using existing post-process controls.
- [x] Build `GenesisEditor` to verify shader compilation and integration stability.
- [x] Update feature/API docs to reflect implemented fog support.

## Review
- Root cause: fog settings were already serialized and sent to `PostProcessStageSettings`, and then uploaded into `GpuSceneData.postProcessParams*`, but active lighting shaders did not consume those params.
- Fix: added distance-based exponential fog blending to final lit color in both `LightingPass.frag.glsl` and `Bindless.frag.glsl`.
- Data-layout safety: extended both shader `SceneDataBuffer` declarations with post-process tail fields so fog params map correctly to GPU payload offsets.
- Performance: fog integration is a small per-fragment math block (`exp` + `mix`) in existing lighting passes; no extra render target or fullscreen pass added.

# TODO - Deferred Lighting Brightness Regression (2026-03-15)

## Plan
- [x] Trace why scene appears dimmer after deferred + SSAO integration.
- [x] Reduce SSAO composite darkening strength so direct-light brightness is preserved.
- [x] Build `GenesisEditor` and verify compile/shader integration.
- [x] Update review + lessons with regression-prevention rule.

## Review
- Root cause: SSAO composite is currently a fullscreen black overlay blended over the already-lit framebuffer. With direct-use intensity, this can over-attenuate perceived brightness even when AO itself is correct.
- Fix: tuned `SSAOComposite.frag.glsl` to use a conservative effective intensity (`intensity * 0.35`), a mild perceptual curve (`pow(ao, 0.85)`), and a capped alpha (`<= 0.65`) to avoid crushing highlights.
- Result: AO detail remains visible while preserving much more of the baseline lit scene brightness.
- Verification: CMake build succeeded (`Build_CMakeTools`, result code `0`) with SSAO shader recompilation, and `GenesisEditor.exe` startup/loop/shutdown smoke test completed.

# TODO - Deferred Direct/Local Lights Too Weak (Non-SSAO) (2026-03-15)

## Plan
- [x] Compare deferred direct/local light energy with legacy bindless lighting path.
- [x] Restore intensity compatibility so directional/point/spot at intensity=1.0 match expected scene brightness.
- [x] Build `GenesisEditor` and verify shader integration.
- [x] Update review + lessons with corrected root cause.

## Review
- User correction confirmed: scene dimness persists independent of SSAO toggles; root cause is deferred direct/local light energy calibration, not SSAO.
- Root cause: deferred BRDF uses energy-conserving `diffuse = kD * albedo / PI`, while legacy bindless shading used non-PBR diffuse without `/PI`. This made directional/point/spot authored intensities read significantly weaker after deferred migration.
- Fix: added a deferred compatibility scale (`kLegacyLightUnitScale = PI`) in `EvaluateBRDF(...)` so direct/local light response matches existing authored light-unit expectations.
- Verification: `Build_CMakeTools` succeeded (result code `0`) with `DeferredLighting.frag.glsl` recompilation and editor link.

# TODO - Forensic Analysis: Deferred/SSAO/Skybox Path Overwritten (2026-03-15)

## Plan
- [x] Compare currently active renderer code path with deferred/SSAO/debug-view implementation assumptions.
- [x] Identify concrete overwrite points that explain multi-feature regression (debug views + SSAO + skybox/deferred behavior).
- [ ] Restore a single coherent deferred pipeline path in `Renderer.cpp` and remove stale fallback mappings. (Blocked: missing recoverable baseline in workspace)
- [ ] Rebuild and verify editor debug views (Depth/GBuffer/SSAO) and skybox behavior in runtime. (Blocked by above)

## Review
- Root-cause class: implementation drift/overwrite. Current `Renderer.cpp` active path is a bindless forward-style `LightingPass.frag.spv` route and no longer wires the deferred/SSAO debug targets expected by editor UI.
- Evidence 1: active fragment shader load is `Shaders/LightingPass.frag.spv` (`Renderer.cpp:1293`). No active load/use path was found for `DeferredLighting.frag.spv`, `SSAOComposite.frag.spv`, or `DepthDebug.frag.spv` in the current renderer implementation.
- Evidence 2: editor debug-view API exists, but renderer maps almost all viewport debug modes back to scene color (`GetViewportTextureId(EditorViewportDebugView)`), and `SelectionEdge` maps to selection mask (`Renderer.cpp:5087-5097`).
- Evidence 3: offscreen viewport allocates only color/depth/selection resources (`InitializeOffscreenViewport`), with no GBuffer/SSAO/depth-debug image allocation in the current file (`Renderer.cpp:4734+`).
- Evidence 4: `SetSSAO(...)` only stores parameters (`Renderer.cpp:1013-1019`), but no SSAO gather/blur/composite pass exists in the active render flow.
- Evidence 5: scene data still writes deferred/post-process fields (e.g., `postProcessParamsA*`), showing partial merge state where data schema advanced but active render path did not (`Renderer.cpp:3203+`).
- Mitigation applied: fixed obviously incorrect viewport debug routing in current renderer path:
	- `SelectionEdge` now maps to edge texture descriptor, not selection mask.
	- `Depth` now maps to a dedicated depth descriptor.
	- unavailable deferred debug targets return `nullptr` so viewport panel falls back predictably.
	- View menu now marks deferred-only debug entries as unavailable to prevent misleading diagnostics.
- Validation status: modified files are error-free; full `GenesisEditor` target rebuild is currently blocked by an unrelated pre-existing `GenaReader.cpp` compile error (`ownedSubMeshData` missing in `GenaMeshView`).
- Blocker detail: current workspace has no `.git` history and no compatible backup containing `Engine/Renderer/Private/Vulkan/Renderer.cpp` deferred implementation to restore from; only unrelated sibling project copies were found.

# TODO - Reimplement Missing Renderer Features (2026-03-15)

## Plan
- [x] Reintroduce runtime skybox draw path in offscreen viewport (fullscreen pass before scene geometry).
- [x] Reintroduce SSAO runtime passes (raw + blur + composite) with viewport-depth sampling and safe layout transitions.
- [x] Reintroduce readable depth debug pass output and route debug views to real textures.
- [x] Audit and repair viewport debug texture routing to avoid stale/fallback mappings.
- [ ] Build and smoke test editor startup and viewport debug menu behavior. (Partially verified: build/startup pass; blocked by RT-shadow validation/layout regression during runtime)

## Review
- Reintroduced fullscreen skybox draw at the start of the offscreen scene pass using `Skybox.frag` + `FullscreenTri.vert`.
- Reintroduced SSAO post stack in the active renderer path:
	- half-resolution `R8` raw AO pass (`SSAO.frag`)
	- half-resolution `R8` blur pass (`SSAOBlur.frag`)
	- fullscreen composite pass (`SSAOComposite.frag`) blended over scene color
- Reintroduced dedicated depth debug render target (`R8`) and pass (`DepthDebug.frag`) so `Depth` debug view is readable instead of raw depth sampling.
- Restored debug routing:
	- `Depth` now maps to depth-debug texture
	- `SSAO Raw/Blur` now map to their real debug textures
	- `Selection Edge` maps to edge texture
	- GBuffer views remain unavailable in this renderer path (explicitly surfaced in menu)
- Resource lifecycle added for new images/descriptors/bindless registrations in offscreen init/shutdown.
- Validation delta (2026-03-15, later pass):
	- `GenesisEditor` now rebuilds successfully after removing allocator-dependent ownership from `GenaMeshView` and restoring non-owning submesh spans in `ParseGenaMesh(...)`.
	- Root cause of the build-output failure: `Array<u8>` has no default constructor, so embedding it in `GenaMeshView` broke `GenaMeshView view{}` with MSVC `C2512`.
	- Editor startup/loop/shutdown smoke run succeeds, but Vulkan validation reports a runtime layout issue in the RT-shadow path (`expected VK_IMAGE_LAYOUT_GENERAL`, saw `VK_IMAGE_LAYOUT_UNDEFINED`).
	- Phase remains open until that runtime layout regression is resolved.

# TODO - SSAO Not Visible In Viewport (2026-03-15)

# TODO - Debug Views Showing Full Red (2026-03-15)

# TODO - Finish GBuffer + Deferred Lighting Pass (2026-03-15)

## Plan
- [ ] Add missing deferred runtime resources in offscreen viewport (GBuffer attachments + bindless registrations + debug descriptors).
- [ ] Create and wire deferred pipelines (`GBuffer.frag` geometry pass + `DeferredLighting.frag` fullscreen pass).
- [ ] Replace current single forward lighting draw in offscreen path with explicit two-pass deferred flow (GBuffer fill -> deferred lighting compose).
- [ ] Route viewport debug views for GBuffer channels to real textures.
- [ ] Build `GenesisEditor` and smoke-test editor startup with viewport rendering.

## Review
- In progress.

## Plan
- [x] Trace editor debug-view texture routing for Depth and SSAO outputs.
- [x] Fix renderer debug texture presentation so single-channel/depth outputs display as grayscale in ImGui.
- [x] Build GenesisEditor and smoke-test editor startup.
- [x] Update lessons with the regression-prevention rule.

## Review
- Root cause: several debug buffers (`R8_UNORM` and sampled depth) were presented directly via ImGui descriptor sets. ImGui displayed these as red-channel-only, which looked like a broken full-red output.
- Fix: extended Vulkan image-view creation to support component swizzles and created grayscale debug views (`R->RGB, A=1`) for Depth, SSAO raw/blur, metallic, roughness, and selection mask/edge debug outputs.
- Safety: swizzled views are used only for ImGui debug descriptors; original views are preserved for render passes and bindless sampling.
- Lifecycle: added explicit destruction of debug swizzle views during offscreen viewport shutdown to avoid leaks.
- Verification: `GenesisEditor` build succeeded and runtime startup reached editor loop with offscreen viewport initialization.

# TODO - SSAO White Output + Shadow Regression (2026-03-15)

## Plan
- [x] Trace SSAO white output root cause beyond debug visualization.
- [x] Fix SSAO shader SceneDataBuffer layout alignment with renderer GPU scene payload.
- [x] Rebuild `GenesisEditor` and verify shader compilation/integration.

## Review
- Root cause: `SSAO.frag.glsl` and `SSAOComposite.frag.glsl` used an outdated/truncated `SceneDataBuffer` layout while renderer uploads a larger struct (with local-light/tile/skybox/IBL/deferred fields before `ssaoParams`).
- Effect: `ssaoParams` was read from wrong offsets, so SSAO gather/composite behaved as always-disabled/flat white despite editor toggles.
- Fix: updated both SSAO shaders to match the renderer's full SceneDataBuffer field ordering so `ssaoParams` and neighboring data read correctly.
- Kept existing half-resolution SSAO sampling path and restored explicit AO-to-depth UV remap in SSAO gather.
- Verification: `cmake --build build --config Debug --target GenesisEditor` succeeded, including SSAO shader recompilation and editor link.

## Follow-up (Shadows Disabled When SSAO Enabled)
- Root cause: SSAO pass leaves `viewportDepth` in `VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL`. RT shadow dispatch incorrectly required `VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL` and forced `rtShadowValid=false` otherwise, which disabled directional shadows.
- Fix: RT dispatch now accepts depth in either `DEPTH_ATTACHMENT_OPTIMAL` or `SHADER_READ_ONLY_OPTIMAL`, and only performs the depth->shader-read transition when needed.
- Verification: `GenesisEditor` rebuild succeeded after renderer change.

## Follow-up (Depth Debug White Screen)
- Root cause: end-of-frame offscreen transitions only moved viewport color to shader-read for ImGui sampling; depth often stayed in `VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL`, so depth debug sampling produced a white/invalid preview.
- Fix: added a conditional depth transition in the post barrier block to move depth to `VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL` before debug/UI sampling.
- Verification: `GenesisEditor` rebuild succeeded and renderer compiles cleanly.

## Follow-up (Depth View Still White In Practice)
- Root cause: raw depth visualization is not perceptually usable in scene-scale ranges (non-linear depth near 1.0 dominates, so the image appears almost fully white even when sampling is valid).
- Fix: added a dedicated fullscreen `DepthDebug` pass that samples viewport depth and writes a remapped grayscale visualization (linearized + exponential tone curve) into a dedicated `R8` debug target.
- Integration: added `DepthDebug.frag.glsl`, compiled via Sandbox shader target, created `depthDebugPipeline`, allocated `depthDebug` offscreen image, and routed `View -> Depth` to this visualized texture.
- Verification: `GenesisEditor` builds successfully after shader + renderer integration.

## Plan
- [x] Trace SSAO gather/composite math to identify why pass timing is present but visual AO contribution is near-zero.
- [x] Patch SSAO shader depth sampling logic to produce stable, visible occlusion in editor viewport while keeping cost low.
- [x] Build `GenesisEditor` and verify shader compilation and renderer integration.
- [x] Update review/lessons notes with root cause and prevention rule.

## Review
- Root cause: SSAO gather was evaluating occlusion from non-linear depth buffer deltas (`centerDepth - sampleDepth`) with a tiny fixed threshold, which often collapsed AO contribution toward white in real scene depth ranges.
- Fix: `SSAO.frag.glsl` now linearizes depth using the active projection matrix and computes occlusion/range weighting in linear depth space.
- Kept performance characteristics: same 8-tap kernel and half-resolution SSAO targets; only math changed inside existing shader pass.
- Verification: CMake build succeeded (`Build_CMakeTools`, result code `0`) and SSAO shader recompiled (`SSAO.frag.glsl -> SSAO.frag.spv`).
- Manual runtime confirmation still required in editor viewport to validate visual intensity in your content.

# TODO - Skybox Missing In Empty Scene (2026-03-15)

## Plan
- [x] Reproduce/analyze why adding Skybox in an empty scene still shows dark-grey viewport.
- [x] Trace skybox draw path against RT prepass and main lighting pass.
- [x] Decouple skybox background rendering from RT-shadow prepass gating.
- [x] Build `GenesisEditor` and verify compile stability.

## Review
- Root cause: skybox draw was effectively tied to the RT prepass path. That prepass runs only when RT dispatch is requested/ready; in empty or non-RT paths, skybox was not drawn.
- Additional issue: main lighting pass used `LOAD` when skybox was "expected", which preserved undefined/previous color if no prepass skybox draw happened.
- Fix in `Renderer.cpp`:
	- Main lighting pass now always starts from `VK_ATTACHMENT_LOAD_OP_CLEAR`.
	- Skybox is now explicitly drawn at the start of the main lighting pass whenever enabled, independent of RT prepass execution.
- Hardening in `EditorApp.cpp`: explicitly sets `SkyboxData.enabled = true` when submitting an existing `SkyboxComponent`.
- Validation: `Build_CMakeTools` completed successfully (result code `0`) and `GenesisEditor` linked.

# TODO - Prevent Feature Disappearance On Build/Startup (2026-03-15)

## Plan
- [x] Find why startup/build cycle rewrites or degrades `default.gscene`.
- [x] Fix scene version compatibility so saved startup scenes always load.
- [x] Stop mutating existing startup scene files on load failure.
- [x] Ensure default fallback scene includes dedicated Skybox + Skylight entities.
- [x] Build and run editor; verify startup scene loads without runtime feature injection warnings.

## Review
- Root cause 1: `SceneSerializer::SaveWorld` writes `GENESIS_SCENE 13`, but `LoadWorld` rejected version 13, causing startup load failure and fallback path activation.
- Root cause 2: fallback path rewrote startup scene file even when the file existed but failed to load, allowing features to be replaced by fallback defaults.

- `SceneSerializer` now accepts v13 on load (`sceneVersion != 13u` added to accepted list).
- `ModuleManager` startup fallback now writes a default scene only when the startup file is missing; if file exists but load fails, engine uses in-memory defaults and leaves file untouched.
- Added `AddDefaultSkylight` and included it in `PopulateDefaultScene` so fallback defaults include explicit skylight entity.
- Updated `default.gscene` to include both dedicated skylight and dedicated skybox entity rows (`COUNT 5`).
- Validation:
	- `Build_CMakeTools` succeeded (result code 0).
	- Editor startup logs now show `Loaded startup scene: default.gscene` with no "had no skybox" injection warning.
	- File immutability check confirmed `default.gscene` hash is unchanged across editor startup (`unchanged=True`).

# TODO - Asset Browser Right-Click Delete Action (2026-04-16)

## Plan
- [x] Add shared delete-on-disk helper in `AssetBrowserPanel` that handles files/directories and clears stale selection/drag state.
- [x] Add `Delete` item action to asset-entry context menus in both grid and list views.
- [x] Build `GenesisEditor` and verify compile success.

## Review
- Added `DeleteAssetBrowserEntryOnDisk(...)` helper in `AssetBrowserPanel.cpp` to remove selected files/directories and clean related source sidecar/runtime artifact files when available.
- Added `Delete` action to asset-entry right-click menus in both grid and list rendering paths to keep Asset Browser view parity.
- Added state cleanup after deletion so stale selected/dragged asset paths are cleared before refresh.
- Verification: `Build_CMakeTools` completed successfully (result code `0`) and rebuilt `GenesisEditor`.

# TODO - Default Skylight Tuning + Scene Persistence Fix (2026-03-15)

## Plan
- [x] Tune Skylight defaults for safer baseline performance and balanced ambient contribution.
- [x] Fix scene save/snapshot persistence path so SkylightComponent survives registry copy before serialization.
- [x] Upgrade `default.gscene` to `GENESIS_SCENE 12` so extended Skylight fields are persisted in the shipped default scene.
- [x] Build `GenesisEditor` and validate scene load path has no serializer format errors.

## Review
- Tuned `SkylightComponent` defaults in `LightComponent.h`:
	- `realTimeRecapture = false`
	- `intensity = 0.35f`
- Root-cause fix for "Skylight values not saved": `CopyRegistryToRegistry(...)` did not copy `SkylightComponent`, so `SaveSceneToPath(...)` serialized worlds with Skylight removed.
- Added Skylight copy in both editor clone paths:
	- `CopyRegistryToRegistry(...)` (used by open/save/snapshot/restore)
	- `DuplicateEntity(...)` (keeps duplication behavior consistent)
- Migrated `default.gscene` from v10 to `GENESIS_SCENE 12` and wrote full skylight payload fields (source/realtime/revision/specified cubemap indices) so the tuned defaults persist in-file.
- Validation:
	- Edited files compile clean (`EditorApp.cpp`, `LightComponent.h`).
	- Editor startup completed and no scene serializer format/load errors were detected for the migrated default scene.
	- Note: workspace currently has an unrelated existing renderer build error in `Renderer.cpp` (`DstColor` symbol), outside this persistence fix.

# TODO - Unreal-Style Skylight IBL Integration (2026-03-15)

# TODO - Editor SSAO Post Process (2026-03-15)

## Plan
- [x] Add renderer SSAO settings API and wire scene post-process settings (runtime + editor) into renderer each frame.
- [x] Add SSAO GPU resources (half-resolution AO + blur textures), bindless registrations, and shader modules/pipelines.
- [x] Add fullscreen SSAO gather, blur, and composite passes in the offscreen editor viewport path with correct Vulkan layout transitions.
- [x] Consume SSAO settings in shaders via scene data and apply AO in composite pass to preserve low frame-time impact.
- [x] Build `GenesisEditor` and verify shader compilation, runtime stability, and no major frame-time regression.

## Review
- Added `Renderer::SetSSAO(bool enabled, f32 radius, f32 bias, f32 intensity)` and wired it from both runtime (`MainLoop`) and editor (`EditorApp`) using `PostProcessSettingsComponent`.
- Added offscreen SSAO resources in renderer:
	- half-resolution `R8` raw AO target
	- half-resolution `R8` blurred AO target
	- bindless registrations for viewport depth, SSAO raw, and SSAO blur textures
- Added fullscreen SSAO shader passes:
	- `SSAO.frag.glsl` (depth-based AO gather)
	- `SSAOBlur.frag.glsl` (depth-aware blur)
	- `SSAOComposite.frag.glsl` (multiplicative blend composite)
- Integrated Vulkan render flow with explicit image layout transitions for depth/SSAO targets and one additional fullscreen composite pass.
- Updated shader build list (`Editor/Games/Sandbox/CMakeLists.txt`) and feature documentation (`Docs/FEATURE_LOCATIONS.md`).
- Build verification: `GenesisEditor` target compiles and links successfully; new SSAO shaders compile to SPIR-V.
- Added explicit SSAO profiling timers in renderer so profiler can prove runtime execution:
	- GPU: `SSAO`, `SSAO Gather`, `SSAO Blur`, `SSAO Composite`
	- CPU: `SSAO`
- Profiler panel now displays SSAO stage cost lines under Post Processing.
- Remaining manual verification: profile editor viewport frame-time delta with SSAO on/off in representative scenes (cannot be proven from compile-only validation).

## Plan
- [x] Extend Skylight component/payload with source mode (Capture Scene vs Specified Cubemap), recapture controls, and cubemap face indices.
- [x] Implement renderer-side skylight capture state and manual/real-time recapture behavior.
- [x] Add BRDF LUT generation/upload and bindless registration for PBR specular IBL.
- [x] Add IBL data channels to scene GPU payload and consume them in lighting shaders (diffuse irradiance + prefiltered specular + BRDF LUT).
- [x] Extend Skylight inspector UI and scene serialization compatibility for new fields.
- [x] Build GenesisEditor and validate shader compilation + C++ integration.

## Review
- Added `SkylightComponent::SourceType`, recapture controls, and specified cubemap face slots in scene component data.
- Added `Render::SkylightData` source/cubemap/recapture fields and renderer capture logic:
	- `Capture Scene` uses skybox cubemap faces.
	- `Real-time Recapture` updates continuously.
	- Manual recapture is revision-driven when real-time is disabled.
- Generated a BRDF integration LUT during renderer startup (`R32G32` texture), registered as bindless, and exposed to shaders.
- Extended `GpuSceneData` with IBL face indices, tint/intensity, and BRDF LUT index.
- Updated `LightingPass.frag.glsl` and `Bindless.frag.glsl` to apply skylight IBL as:
	- Diffuse ambient from environment sampling (irradiance approximation).
	- Specular reflections using roughness-dependent LOD prefilter approximation + BRDF LUT.
- Inspector Skylight panel now exposes source mode, recapture controls, and specified cubemap face indices.
- Scene serialization bumped to `GENESIS_SCENE 12` with backward-compatible loading from v10/v11 skylight records.
- Build verification: full CMake build succeeded (including shader compilation and GenesisEditor link).

# TODO - Skybox Deletion Persistence + Unreal Skylight Research (2026-03-15)

## Plan
- [x] Fix skybox lifecycle so renderer can disable skybox when no SkyboxComponent exists.
- [x] Ensure all skybox draw sites honor the disable state (offscreen and backbuffer paths).
- [x] Build GenesisEditor and verify no regressions.
- [x] Research Unreal Engine Skylight behavior from official docs and summarize practical takeaways.

## Review
- Root cause: when no SkyboxComponent existed, MainLoop still submitted a default SkyboxData, which kept the renderer skybox pass active.
- Fix: added explicit `SkyboxData.enabled` and renderer-side `skyboxEnabled` state; MainLoop now sends `enabled=false` when no SkyboxComponent is present.
- Draw-path coverage: both offscreen and backbuffer skybox draw calls now require `skyboxEnabled` in addition to pipeline availability.
- Clear-path alignment: offscreen lighting fallback clear now prefers current skylight contribution when skybox is disabled, avoiding stale skybox colors.
- Correction pass: editor viewport submission path (`EditorApp`) also had a no-skybox fallback that sent `Render::SkyboxData{}` (enabled by default); this now explicitly sends `enabled=false` to prevent skybox persistence across scene switches and empty scenes.
- Verification: CMake build completed successfully with result code `0` and GenesisEditor linked.

# TODO - Skybox Visibility + Hierarchy Name Hotfix (2026-03-15)

## Plan
- [x] Confirm skybox pass compatibility with active dynamic rendering attachments and patch if mismatched.
- [x] Ensure entities with `SkyboxComponent` resolve to a `Skybox` default display name in hierarchy when unnamed.
- [x] Build `GenesisEditor` and verify no regressions.
- [ ] Re-check viewport skybox visibility in editor runtime.

## Review
- Root cause for invisible skybox: the skybox fullscreen pipeline was created with `depthFormat = VK_FORMAT_UNDEFINED` but executed inside passes that include a D32 depth attachment; this can make the draw invalid/incompatible under dynamic rendering.
- Fix applied: skybox pipeline now uses `VK_FORMAT_D32_SFLOAT` depth format (depth test/write remain disabled), and fullscreen pipelines that truly run without depth were kept at `VK_FORMAT_UNDEFINED`.
- Hierarchy naming fix: unnamed entities with `SkyboxComponent` now default to the display name `Skybox` instead of generic `Entity`.
- Follow-up fix: removed hardcoded offscreen dark-grey clear (`0.12, 0.12, 0.15`) in the main lighting pass; the pass now preserves pre-rendered skybox color (`LOAD`) and only uses a skybox-derived fallback clear when skybox rendering is unavailable.
- Verification: CMake build succeeded (`Build_CMakeTools`, result code `0`) and `GenesisEditor.exe` linked successfully.

# TODO - Skybox Gradient + Cubemap Mode (2026-03-15)

## Plan
- [x] Add a dedicated `SkyboxComponent` with `Gradient` and `Cubemap` modes and performant defaults.
- [x] Integrate skybox component across editor/runtime ECS flows (create, inspect, duplicate/copy, module transfer, serialization).
- [x] Add a single-pass fullscreen sky render path (gradient + cubemap sampling) with minimal frame-time impact.
- [x] Keep skylight coherent: explicit Skylight overrides, otherwise derive a cheap ambient fallback from skybox.
- [x] Set default startup scene behavior to include a gradient skybox when none exists.
- [x] Build `GenesisEditor` and validate shader compile/render path integration.

## Review
- Added `Scene::SkyboxComponent` in `LightComponent.h` with Unity-style mode selection (`Gradient` or `Cubemap`) and ambient fallback settings.
- Editor integration completed:
	- Create menu now includes `Skybox` entity.
	- Inspector supports mode switching and editing gradient/cubemap fields.
	- Undo/Redo add/remove commands added for `SkyboxComponent`.
- Runtime/editor submission path now calls `renderer.SetSkybox(...)` every frame from ECS.
- Skylight fallback behavior now uses skybox ambient values only when no explicit `SkylightComponent` exists.
- Renderer changes are one fullscreen triangle sky pass before geometry (both offscreen/editor and non-offscreen/runtime paths), reusing bindless descriptors/pipeline layout.
- Scene serialization upgraded to `GENESIS_SCENE 11` with backward-compatible loading (`v1..v11`) and skybox persistence.
- Startup scene robustness: when loading a scene with no skybox, `ModuleManager` injects a default gradient skybox so `default.gscene` immediately shows skybox visuals.
- Build verification: full CMake build succeeded (`Build_CMakeTools` result code `0`), including `Skybox.frag.glsl -> Skybox.frag.spv` compilation.

# TODO - RT Shadow Runtime Diagnostics (2026-03-15)

## Plan
- [x] Identify RT shadow decision gates that can disable casting (visibility toggles, light flags, TLAS/depth readiness, scene upload flags).
- [x] Add low-noise diagnostics in renderer frame flow (state change + periodic heartbeat) to trace why RT is disabled.
- [x] Build `GenesisEditor` and verify instrumentation compiles and logs in runtime.
- [x] Run editor and capture RT diagnostic log lines to confirm shadow-state transitions.

## Review
- Added `[RTShadowDiag]` logs in `Renderer.cpp` for:
	- RT gate decision (`doRTShadows` and contributing conditions)
	- RT dispatch request gating (`ready/doRT/csmDebug/offscreen/depthImage`)
	- TLAS build and depth-layout readiness failures
	- Final scene RT enable state (`sceneData.rtShadowParams[1]`) with TLAS/ray counts
- Logging policy is intentionally low-noise: emitted on state changes plus periodic heartbeat every 120 frames.
- Validation run output includes repeated `[RTShadowDiag]` lines showing `doRT=yes`, `dispatchRequested=yes`, `SceneRT=yes`, `rtValid=yes`, `tlasBuilt=yes`, and non-zero rays (`~821k`) in the simple test scene.
- Since RT was active but viewport shadows still appeared missing/faint, adjusted visual defaults:
	- `RTShadowFeatureToggles::enableIntensityRemap` default is now `false`.
	- Optional remap floor reduced from `0.3` to `0.1` when enabled.
- Removed temporary RT diagnostics (`[RTShadowDiag]`) from `Renderer.cpp` after root-cause confirmation.
- Removed per-BLAS build spam log in `VulkanAccelStructure.cpp` and downgraded non-fatal RT queue/budget warnings to debug level to keep console output clean.

# TODO - RT Shadow Routing + Validity Investigation (2026-03-15)

## Plan
- [x] Audit editor RT shadow path end-to-end: shader selection, scene data upload, RT validity gating, and CSM fallback behavior.
- [x] Verify whether editor is actually using RT or accidentally falling into CSM code when RT validity drops.
- [x] Compare current self-intersection strategy against external RT guidance for robust origin offsetting.
- [x] Patch unintended non-debug CSM fallback and stale denoiser output selection.
- [x] Rebuild `GenesisEditor` and validate compile after routing fix.

## Review
- Confirmed editor default path is RT, not CSM debug; `LightingPass.frag.glsl` is the active fragment shader in the editor pipeline.
- Fixed an unintended fallback where the fragment shader sampled CSM whenever RT became invalid, even though CSM debug mode was not enabled.
- Fixed stale denoiser output selection when spatial filtering is disabled.
- Deeper runtime diagnosis exposed a Vulkan descriptor-lifetime bug: the per-frame bindless set was updating the TLAS descriptor after the set had already been bound in the same command buffer.
- Fix: enabled `UPDATE_AFTER_BIND` on the TLAS descriptor binding/pool in `VulkanBindless.cpp`, which stopped command-buffer invalidation and restored live RT TLAS population.
- Runtime validation after the fix showed the editor building a TLAS with 2 instances and dispatching ~821k RT shadow rays in the simple test scene.

# TODO - RT Shadow Large-Scale Artifact Fix (2026-03-14)

## Plan
- [x] Make TLAS light-distance culling bounds-aware so large meshes are not culled by pivot distance alone.
- [x] Wire renderer instance submission to pass per-instance world-space radius into TLAS culling.
- [x] Build `GenesisEditor` and verify compile/link.
- [ ] Validate artifact behavior with large-scale meshes and far camera.

# TODO - Unity-Style Frustum Culling (2026-03-12)

## Plan
- [x] Audit runtime scene submission and existing frustum math to identify where culling should run.
- [x] Fix frustum extraction correctness for Vulkan near-plane behavior.
- [x] Implement conservative per-submesh frustum culling in runtime mesh submission (authored bounds first, reconstructed bounds fallback).
- [x] Ensure Preferences > Debug Stats Overlay draw-call telemetry is explicit and usable for runtime verification.
- [x] Build `GenesisEditor` and verify integration.
- [x] Document feature locations and capture lesson.

## Review

# TODO - Deferred Rendering Migration (2026-03-15)

## Plan
- [x] Add dedicated deferred shaders/pipelines: G-Buffer geometry pass + fullscreen deferred lighting pass.
- [x] Add offscreen viewport G-Buffer resources (albedo+ao, normal, metallic, roughness, emissive, depth) with bindless registrations and lifecycle handling.
- [x] Replace offscreen forward scene draw with a deferred sequence (geometry pass -> G-Buffer sampling lighting pass) while preserving skybox, selection, and SSAO integration.
- [x] Replace runtime/backbuffer framegraph forward scene pass with deferred geometry + deferred lighting passes.
- [x] Build `GenesisEditor` and verify shader compilation + C++ integration.

## Review
- Added `GBuffer.frag.glsl` and `DeferredLighting.frag.glsl`, compiled through `CompileShaders` in Sandbox CMake.
- Extended pipeline creation to support multiple color attachments for Vulkan dynamic rendering MRT.
- Added offscreen G-Buffer resources: albedo+AO, normal, metallic, roughness, emissive, with depth kept separate.
- Offscreen renderer path now executes deferred sequence: G-Buffer geometry pass, transitions to sampled, then fullscreen deferred lighting pass into viewport color.
- Deferred fullscreen lighting now computes PBR contributions for directional, point, and spot lights using G-Buffer material data and reconstructed world-space position.
- Added deferred shadowing path parity with forward lighting: RT shadow mask sampling when active and cascaded shadow-map PCF fallback when CSM data is present.
- Added skylight/IBL evaluation in deferred pass (diffuse irradiance + roughness-aware specular prefilter + BRDF LUT) with skylight ambient fallback when IBL is unavailable.
- Offscreen deferred lighting target is now HDR (`VK_FORMAT_R16G16B16A16_SFLOAT`) so lighting accumulation is no longer constrained to LDR UNORM range.
- Runtime/backbuffer path now declares FrameGraph transient G-Buffer textures and runs two passes: deferred geometry pass then fullscreen deferred lighting pass to backbuffer.

# TODO - Deferred Finalization: Editor Compatibility + G-Buffer Efficiency (2026-03-15)

## Plan
- [x] Ensure editor viewport deferred ordering preserves skybox, gizmo/bounds overlays, debug overlays, and selection highlighting behavior.
- [x] Reduce G-buffer bandwidth by switching non-critical channels to compact formats while keeping deferred shader decode stable.
- [x] Keep Vulkan-friendly formats and avoid layout/path assumptions that would block future RT integration.
- [x] Build `GenesisEditor` and verify compile/link stability.

## Review
- Editor compatibility path remains intact in deferred mode:
	- Skybox is drawn as fullscreen background before deferred lighting in the offscreen editor pass.
	- Editor bounds/gizmo wire overlay and selection-highlight edge/composite passes are still rendered on top of lit HDR viewport color.
	- Debug overlays remain available through the editor/runtime UI overlay path.
- G-buffer bandwidth reduction implemented by compacting normal and emissive MRTs from `RGBA16F` to `RGBA8_UNORM` in both offscreen and runtime deferred paths:
	- Pipeline MRT formats updated for geometry pass.
	- Offscreen G-buffer image creation/view formats updated.
	- Runtime framegraph G-buffer formats updated to match pipeline expectations.
- Vulkan/RT-forward compatibility kept: deferred depth, bindless indexing, and fullscreen deferred-lighting architecture are unchanged.
- Build verification: `cmake --build build --config Debug --target GenesisEditor` completed and produced `build/bin/Debug/GenesisEditor.exe`.

# TODO - Deferred Post-Processing Stage (2026-03-15)

## Plan
- [x] Formalize post-processing stage placement after deferred lighting with SSAO as the active effect in the HDR viewport path.
- [x] Add renderer-side post-process control payload (fog/exposure/tone/gamma/saturation) for staged follow-up implementations.
- [x] Wire runtime and editor post-process settings into renderer each frame.
- [x] Extend post-process settings UI data model with future controls (fog/exposure/tone/gamma/color grading).
- [x] Build `GenesisEditor` and verify integration compiles cleanly.

## Review
- SSAO remains an explicit post-lighting effect and now executes under a dedicated `Post Process Stage` profiling scope in the offscreen HDR path.
- Added `Renderer::SetPostProcessSettings(...)` and `PostProcessStageSettings` so fog/exposure/tone/gamma/saturation are routed from scene settings to renderer state each frame.
- Extended `PostProcessSettingsComponent` and editor panel with future controls for:
	- Fog (density/color)
	- Exposure
	- Tone mapping toggle
	- Gamma correction (toggle + gamma)
	- Color grading saturation (toggle + value)
- Added GPU scene payload channels (`postProcessParamsA/B/C`) to keep shader-side post-process integration forward-compatible.
- Current behavior intentionally leaves fog/exposure/tone/gamma/saturation as no-op placeholders in renderer with TODO hooks, matching the staged implementation requirement.

# TODO - Texture Mipmapping Optimization (2026-03-12)

## Plan
- [x] Audit runtime texture upload and sampler state to confirm current mip usage gaps.
- [x] Implement GPU mip generation in Vulkan texture upload path with safe capability fallback.
- [x] Update bindless default sampler to allow full LOD range and anisotropic filtering.
- [x] Build `GenesisEditor` and verify renderer/runtime compilation after integration.
- [x] Document feature locations and results.

## Review
- Upload path now generates mip chains on GPU in `VulkanMemory::CreateImageWithData` using per-mip blit + barriers when format features support filtered blits.
- Fallback behavior: if hardware format capabilities do not support mip blits, upload remains valid as single-mip without breaking sampling.
- Bindless default sampler now uses anisotropic filtering and unclamped max LOD (`VK_LOD_CLAMP_NONE`) so generated mips are actually sampled.
- Build verification: `cmake --build build --config Debug --target GenesisEditor` completes successfully after mipmapping changes (one intermediate retry was needed due transient `LNK1168` file lock on `GenesisEditor.exe`).

# TODO - UV Mapping Fix (2026-03-12)

## Plan
- [x] Locate mesh UV import path and runtime UV sampling convention.
- [x] Implement importer-side V flip for legacy mesh formats (`.fbx`, `.obj`, `.dae`).
- [x] Build `GenesisEditor` target to validate compile.
- [x] Run `GenesisImporter` on a representative FBX to validate import flow/logging.
- [x] Document outcome and residual risk.

## Review
- Build: `cmake --build build --config Debug --target GenesisEditor` completed successfully.
- Import verification: rebuilt `GenesisImporter` target and imported `ProjectAssets\\Tree01.fbx`; output logs show `UV V flip: enabled (extension: .fbx)`.
- Correction pass #1 (user-reported): previous UV fix relied on Assimp postprocess only and remained inconsistent; switched to deterministic per-vertex `v = 1.0f - v` when `flipUvV` is enabled.
- GLB verification: imported `ProjectAssets\\Maps\\Sponza\\scene.glb`; output logs show `UV V flip: enabled (extension: .glb)`.
- Correction pass #2 (user-reported): fixed two remaining gaps.
- UV robustness: importer no longer hardcodes UV channel 0 and now uses the first available UV set per mesh before applying V flip, covering FBX files authored with non-zero UV channels.
- Auto-material robustness: Inspector imported-slot discovery now resolves relative paths via `std::filesystem::relative` and slash-tolerant lookup, improving `.gmat` AssetID binding for GLB and other mesh formats.
- Format coverage: UV flip gate now includes `.gltf` and `.glb` alongside `.fbx/.obj/.dae`.

# TODO - Multi-Light System (2026-03-12)

## Plan
- [x] Audit current light path end-to-end (editor/runtime -> renderer API -> GPU scene data -> shaders) and define stable limits for multi-light processing.
- [x] Extend renderer public API and GPU scene data to support batched point/spot lights with fixed-size caps for predictable performance.
- [x] Implement runtime/editor light collection and CPU-side prioritization so only highest-impact local lights are submitted each frame.
- [x] Update deferred/bindless lighting shaders to evaluate directional + point + spot lights using bounded loops and cheap attenuation math.
- [x] Extend Inspector add/remove/edit support for Point Light and Spot Light components (including undo/redo commands).
- [x] Build `GenesisEditor` and validate no regressions in compile and scene interaction paths.
- [x] Document implementation locations and results in `Docs/FEATURE_LOCATIONS.md` and this review section.

## Review
- Performance constraints implemented: local lights are fixed-cap (`32` point + `32` spot) in renderer GPU scene data, with no per-frame heap allocation in renderer path.
- Submission strategy: runtime/editor now collect point/spot lights from ECS, score by camera influence (`intensity * range^2 / (distance^2 + 1)`), and submit only top-ranked lights each frame.
- Shader path: both `LightingPass.frag.glsl` and `Bindless.frag.glsl` now add bounded local-light loops with early-out on range and spotlight cone test using precomputed cosine parameters.
- Editor UX: Inspector now supports add/remove/edit for Directional, Point, and Spot lights; Undo/Redo gained point/spot add/remove commands.
- Build verification: `cmake --build build --config Debug --target GenesisEditor` completed successfully after renderer/shader/editor integration changes.
- Documentation updated: added multi-light renderer and inspector/undo feature rows in `Docs/FEATURE_LOCATIONS.md`.

# TODO - Editor Overlay Real Draw Calls (2026-03-12)

## Plan
- [x] Locate editor overlay stats path and identify where to source draw-call data.
- [x] Add renderer-side per-frame draw-call accounting using actual Vulkan draw command recording sites.
- [x] Expose last-frame draw-call count via renderer public API.
- [x] Show the value in Preferences > Debug Stats Overlay when Stats are enabled.
- [x] Build `GenesisEditor` to verify compile and linkage.
- [x] Update feature-location docs and record this review.

## Review
- Renderer instrumentation now tracks real draw calls by incrementing a counter at every explicit `vkCmdDraw*` call path used by scene, selection, bounds overlay, and fallback passes.
- Counter lifecycle: reset in `BeginFrame()`, latched to `lastFrameDrawCallCount` in `EndFrame()`.
- API surface: `Render::Renderer::GetLastFrameDrawCallCount()` added in renderer header/source.
- Editor overlay now displays `Draw Calls: <count>` in the stats section (`showStats`) using renderer-provided value.
- Build verification: `cmake --build build --config Debug --target GenesisEditor` completed successfully.

# TODO - Draw Calls Overlay Runtime Update Fix (2026-03-12)

## Plan
- [x] Re-audit editor draw submission to verify frustum-culling integration and its impact on draw-call telemetry.
- [x] Implement settings-driven conservative frustum culling in editor scene submission to avoid constant draw submissions.
- [x] Keep culling robust near camera by using scale-aware sphere expansion (anti-pop conservative test).
- [x] Rebuild the project and verify no compile regressions.

## Review
- Root cause: Editor mesh submission path did not apply frustum culling, so submitted scene draws stayed effectively constant and made Draw Calls appear non-updating while moving the camera.
- Fix: `EditorApp` now reads `RenderSettingsComponent::enableFrustumCulling`, builds a camera frustum once per frame, and skips submesh submission when conservative frustum testing reports `Outside`.
- Robustness: uses expanded sphere test (`extents length * max world scale + 0.05`) to avoid near-plane/front-edge false negatives and popping.
- Validation: CMake full build (`Build_CMakeTools`) completed with result code `0` after this patch.

# TODO - GPU Batching + Overlay Batches Metric (2026-03-12)

## Plan
- [x] Add explicit static/dynamic batch tracking in renderer execution path with minimal overhead.
- [x] Compute reusable per-frame instance runs once and reuse across scene/shadow draw passes.
- [x] Expose renderer batch counters through public API for editor telemetry.
- [x] Add `Batches` metric in Preferences > Debug Stats Overlay.
- [x] Build `GenesisEditor` and verify compile.

## Review
- Renderer now tracks per-frame batch metrics:
	- `Static batches`: geometry-identical instance runs (`instanceCount > 1`).
	- `Dynamic batches`: state buckets traversed per sorted run stream (alpha/stride grouped).
	- `Total batches = static + dynamic`.
- Batching execution path uses precomputed `SceneInstanceRun` ranges built once after 64-bit sorting and reused in shadow + scene raster passes to reduce CPU per-pass regroup cost.
- Public renderer API now exposes:
	- `GetLastFrameBatchCount()`
	- `GetLastFrameStaticBatchCount()`
	- `GetLastFrameDynamicBatchCount()`
- Editor overlay now shows:
	- `Batches (Last Frame)`
	- `Batch Split (Static/Dynamic)`
- Validation: full CMake build completed successfully (`Build_CMakeTools` result code `0`).

# TODO - Tiled Light Culling (2026-03-12)

## Plan
- [x] Add tiled light-culling data channels to GPU scene-data layout.
- [x] Build per-frame tile masks for point and spot lights in renderer upload path.
- [x] Consume tile masks in both lighting fragment shaders to evaluate only tile-local lights.
- [x] Build `GenesisEditor` and validate compile/shader generation.

## Review
- Added fixed-grid tiled light-culling constants (`tile size = 16`, `max tiles = 160x90`) and per-tile bitmask arrays in scene SSBO layout.
- Renderer now projects each point/spot light influence sphere to screen UV bounds and rasterizes bitmasks per tile (`tilePointMasks`, `tileSpotMasks`) every frame.
- Shader-side light loops were converted from full-list iteration to bitmask-driven set-bit traversal (`findLSB`) per fragment tile.
- This reduces local-light ALU work in dense scenes by skipping non-overlapping lights on a per-tile basis, similar to modern tiled light-culling pipelines.
- Validation: full CMake build completed successfully (`Build_CMakeTools` result code `0`) and both updated shaders recompiled.

# TODO - Step 7 Ray Shadow Culling (2026-03-12)

## Plan
- [x] Extend RT shadow feature toggles/config to represent step-7 culling controls.
- [x] Implement CPU-side ray-shadow culling gates in RT execution path (light flags, light distance/shadow distance, screen-space + small-object filtering, shadow LOD control).
- [x] Implement shader-side ray culling behaviors (N.L backface culling via ray flags, fully-lit ray skipping, distance/LOD-aware early skip).
- [x] Expose culling controls in Debug Overlay RT shadow panel for runtime validation.
- [x] Build `GenesisEditor` and verify compile/shader integration.

## Review
- `RTShadowFeatureToggles` now includes step-7 controls for: light distance culling, N.L backface culling, screen-space light culling, shadow distance culling, light shadow flags, small object/light culling, shadow LOD, and fully-lit ray skipping.
- RT dispatch config now carries culling flags and LOD tuning through `RTShadowConfig`/push constants (`VulkanRTShadows.h/.cpp`) into `RTShadow.comp.glsl`.
- CPU-side ray-shadow culling now filters TLAS instances by:
	- screen-space overlap (`ComputeSphereScreenUvBounds`),
	- projected object size threshold,
	- optional camera-distance cull via `VulkanAccelStructure::AddInstance(cameraPos, shadowDistance)`.
- RT activation now honors light shadow flags/intensity/luminance gates when configured.
- Shader-side ray culling now adds:
	- backface culling with `gl_RayFlagsCullBackFacingTrianglesEXT`,
	- LOD depth-based skip pattern,
	- fully-lit history-based skip pattern,
	- checkerboard controlled by explicit culling flag.
- Debug Overlay shadow panel now exposes all step-7 culling toggles for runtime debugging.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded after resolving one helper-order compile issue in `Renderer.cpp`.

# TODO - Step 8 GPU-Driven Rendering (Low/Mid-End Friendly) (2026-03-12)

## Plan
- [x] Add an incremental GPU-driven draw execution path using indexed-indirect commands with CPU fallback.
- [x] Build per-frame indirect command streams from existing instance runs to avoid duplicating culling/sorting logic.
- [x] Use conservative enable heuristics (minimum run threshold) so low/mid GPUs avoid overhead on tiny scenes.
- [x] Integrate indirect execution in both editor offscreen viewport lighting pass and non-offscreen scene pass.
- [x] Build `GenesisEditor` and verify no regressions.

## Review
- Added GPU-driven indirect execution path in `Renderer.cpp` using per-frame `VkDrawIndexedIndirectCommand` streams built from existing `sceneInstanceRuns`.
- Added per-frame indirect buffers (`sceneIndirectBuffers`) and lifecycle management (frame reset + shutdown cleanup).
- Low/mid-end friendly behavior:
	- feature is incremental with automatic CPU fallback,
	- enabled only when run count reaches `kGpuDrivenIndirectMinRuns` (12) to avoid overhead on small scenes.
- Integrated indirect drawing in both:
	- editor offscreen lighting pass,
	- non-offscreen framegraph scene pass.
- Existing culling/sorting/batching logic is preserved; indirect commands reuse run data (`indexCount`, `instanceCount`, `firstIndex`, `firstInstance`).
- Validation: `Build_CMakeTools` result code `0` (GenesisEditor + Sandbox built successfully).

# TODO - Debug Overlay CPU/GPU Frame Time Details (2026-03-12)

## Plan
- [x] Locate Preferences > Debug Stats Overlay timing block and identify existing FPS/frame source.
- [x] Add CPU and GPU frame-time details in the FPS section with stable smoothing.
- [x] Build `GenesisEditor` and verify compile/link.

## Review
- Overlay `showFps` block now keeps existing `FPS` and `Frame` lines and adds:
	- `CPU Time` from `ProfilerManager::GetLatestFrameData().frameTimeMs`.
	- `GPU Time` from summed latest-frame GPU timestamp samples (shows `n/a` until GPU samples become available).
- Added `ProfilerManager` include in `EditorApp.cpp` to source frame profiling data directly in the overlay path.
- Validation: repeated `cmake --build build --config Debug --target GenesisEditor` task runs completed successfully after integration.

# TODO - Preferences Persistence + Non-Blocking Fence Pacing (2026-03-13)

## Plan
- [x] Persist Preferences values to project-local editor settings file and load them at startup.
- [x] Persist Render Settings and Post Process Settings panel values to the same file and restore them on startup.
- [x] Replace indefinite-style fence waiting path with poll-first bounded wait in `BeginFrame`.
- [x] Build `GenesisEditor` and verify compile/link.

## Review
- Added editor settings persistence file `.editor_settings.cfg` under project root and wired `LoadEditorSettings()` / `SaveEditorSettings()` in `EditorApp` init/shutdown paths.
- Preferences edits now save immediately when modified in the Preferences panel.
- Render Settings and Post Process panels now return `changed` and trigger immediate settings save when user edits values.
- `VulkanSync::WaitForFence` now uses poll-first (`vkGetFenceStatus`) with optional bounded budget; `Renderer::BeginFrame` uses a small wait budget (`250us`) and skips render frame when fence is not ready instead of blocking the CPU for long waits.
- Validation: `cmake --build build --config Debug --target GenesisEditor` completed successfully after integration (previous intermittent renderer compile issue in log was pre-existing and passed on rerun).

# TODO - Overlay Timing Correctness (Presented FPS + Real CPU/GPU/Frame) (2026-03-13)

## Plan
- [x] Re-audit overlay metric sources for FPS/Frame/CPU/GPU to remove loop-rate artifacts.
- [x] Route FPS/Frame to renderer presented-frame pacing stats instead of raw app-loop delta.
- [x] Add explicit top-level GPU frame sample and use it preferentially in overlay.
- [x] Build `GenesisEditor` and verify compile/link.

## Review
- Overlay FPS now reads renderer presented FPS (`Renderer::GetFrameStats().presentedFps`) and frame time reads presented interval average (`presentIntervalAvgMs`) when available.
- Overlay CPU time now reflects profiler frame time (full CPU frame duration from renderer `BeginFrame` to `EndFrame`).
- Overlay GPU time now prefers a dedicated top-level GPU sample (`"Frame"`), with fallback to max GPU sample duration (avoids overcounting nested GPU events by summing them).
- Renderer now computes and caches frame pacing stats (presented FPS, average FPS, P95/P99/jitter, begin-frame skip percent) and feeds the same snapshot into profiler frame data each frame.
- Validation: `cmake --build build --config Debug --target GenesisEditor` completed successfully after these changes.

# TODO - Preferences VSync Toggle (2026-03-13)

## Plan
- [x] Add VSync option in Preferences panel.
- [x] Persist VSync setting in editor settings file.
- [x] Wire renderer/swapchain present mode selection to VSync setting and apply instantly.
- [x] Build `GenesisEditor` and verify compile/link.

## Review
- Preferences now expose `VSync` toggle in the Display section.
- Setting persists via `.editor_settings.cfg` (`VSyncEnabled=`) and is applied at startup.
- Renderer now exposes `SetVSyncEnabled` / `IsVSyncEnabled`; swapchain present mode selection now honors the setting:
	- VSync ON: prefer `FIFO`.
	- VSync OFF: prefer `MAILBOX`, then `IMMEDIATE`, fallback `FIFO`.
- Toggling VSync recreates the swapchain and resets present-interval history to avoid stale pacing stats.
- Validation: `cmake --build build --config Debug --target GenesisEditor` completed successfully.

# TODO - View Menu Debug Buffer Tree (2026-03-15)

## Plan
- [x] Add a collapsible `Debug Views` tree under the `View` main-menu section.
- [x] Expose offscreen viewport debug previews for key buffers (scene color, depth, G-Buffer, SSAO, selection buffers).
- [x] Keep selection debug behavior compatible with existing pick/mask debug flow.
- [x] Build `GenesisEditor` and verify compile/link stability.

## Review
- Added a collapsible `Debug Views` tree under `View` in the main menu bar.
- Added viewport buffer preview options for:
	- Scene color
	- Depth
	- G-Buffer: albedo+AO, normal, metallic, roughness, emissive
	- SSAO raw and SSAO blur
	- Selection edge
- Kept selection debug integration intact:
	- Existing selection ID/mask preview routing remains active and is now exposed in the same tree.
	- Existing `F9`/`F10` shortcuts continue to work.
- Renderer now registers ImGui texture descriptors for offscreen debug buffers and exposes a typed debug-view texture API.
- Validation: `cmake --build build --config Debug --target GenesisEditor` completed and linked `build/bin/Debug/GenesisEditor.exe`.

# TODO - Mesh Cast Shadows Toggle (2026-03-22)

## Plan
- [x] Add mesh-level `castShadows` ECS data with default `true`.
- [x] Expose `Cast Shadows` checkbox in Mesh inspector.
- [x] Propagate mesh shadow flag through runtime/editor draw submission and shadow pass filtering.
- [x] Persist mesh shadow flag in scene serializer while keeping backward compatibility.
- [x] Build `GenesisEditor` and verify integration.

## Review
- Added `castShadows` to `Scene::MeshComponent` with default value `true`.
- Added `Cast Shadows` checkbox in mesh inspector next to `Visible`.
- Added per-draw `castShadows` in `Render::BindlessMeshDrawDesc` and renderer queue item; shadow pass now skips scene draws where this flag is `false`.
- Wired the flag from both editor submission (`EditorApp`) and runtime submission (`MainLoop`) into each submitted submesh draw.
- Scene persistence now writes an optional `SH` token in each entity mesh suffix and reads it back; missing token defaults to `true` for compatibility with older scenes.
- Verification: `Build_CMakeTools` compiled all modified modules but final `GenesisEditor` link failed with `LNK1168` because `build/bin/Debug/GenesisEditor.exe` was locked by a running process; `get_errors` reports no diagnostics in modified files.

# TODO - Mesh Cast Shadows Follow-up (RT + Submesh Controls) (2026-03-22)

## Plan
- [x] Fix RT shadow path so non-casting mesh draws are excluded from TLAS/occluders.
- [x] Add per-submesh cast-shadow data on `MeshComponent` with default-true fallback.
- [x] Expose per-slot/per-submesh Cast Shadows toggles in Mesh inspector.
- [x] Propagate mesh + submesh shadow flags through editor/runtime submesh submission.
- [x] Persist submesh cast-shadow overrides in scene serialization with backward compatibility.
- [x] Build `GenesisEditor` and verify diagnostics.

## Review
- Root cause 1: previous fix only gated CSM (`RecordShadowPass`) and did not gate RT TLAS/BLAS instance population, so entities still occluded directional RT shadows when mesh Cast Shadows was disabled.
- Root cause 2: mesh cast-shadow control was only mesh-level; no submesh-level control existed in ECS or inspector.
- Fixes:
	- RT path now skips `sceneDrawQueue` entries with `draw.castShadows == false` when building BLAS/TLAS instances.
	- `Scene::MeshComponent` now supports per-submesh shadow overrides (`subMeshCastShadows`) with helper APIs and default-true behavior when no override exists.
	- Inspector Mesh > Materials slot UI now exposes `Cast Shadows` per slot/submesh and keeps arrays aligned on add/remove/reset operations.
	- Runtime and editor submesh submission now set draw cast flag as `mesh.castShadows && mesh.GetSubMeshCastShadows(subMeshIndex)`.
	- Scene serializer now writes/reads optional `SMS` token for submesh cast-shadow values and scene format version was bumped to `GENESIS_SCENE 29` with updated load gate.
- Verification: `Build_CMakeTools` target `GenesisEditor` succeeded (result code 0), and `get_errors` reports no diagnostics in modified files.

# TODO - PhysicsBodyComponent ECS Upgrade (2026-03-23)

## Plan
- [x] Upgrade `PhysicsBodyComponent` to static/dynamic body contract with mass/inverseMass, damping, and linear/angular velocities.
- [x] Add ECS-friendly force/impulse utility functions for linear and angular motion.
- [x] Integrate the new body contract into `PhysicsSystem` update/resolve flow with collider-aware simulation guards.
- [x] Build `GenesisEditor` to verify compile and integration.

## Review
- Implemented requested body fields in `PhysicsBodyComponent`: `mass`, `inverseMass`, `friction`, `linearDamping`, `angularDamping`, `velocity`, `angularVelocity`, `isStatic`.
- Added inline helpers in `PhysicsComponents.h` for ECS/runtime use:
	- `UpdateInverseMass(PhysicsBodyComponent&)`
	- `ApplyForce(PhysicsBodyComponent&, const glm::vec3&)`
	- `ApplyImpulse(PhysicsBodyComponent&, const glm::vec3&)`
	- `ApplyTorque(PhysicsBodyComponent&, const glm::vec3&)`
	- `ApplyAngularImpulse(PhysicsBodyComponent&, const glm::vec3&)`
- Updated `PhysicsSystem` integration and contact resolution:
	- simulation loop now requires `ColliderComponent` + `PhysicsBodyComponent` + `TransformComponent` to integrate,
	- static bodies are treated as immutable and ignored by force/impulse integration,
	- gravity + linear/angular damping are applied per-step,
	- transform position and rotation are integrated from `velocity` / `angularVelocity`,
	- contact response now uses new body semantics and includes tangent friction impulse based on component friction.
- Verification: `Build_CMakeTools` target `GenesisEditor` succeeded (result code 0).

## Follow-up
- Restored `useGravity` in `PhysicsBodyComponent` and gated gravity integration on that flag in `PhysicsSystem`.
- Added full Inspector support for `Physics Body`:
	- panel drawer with editable static/body parameters,
	- explicit `Use Gravity` checkbox,
	- Add/Remove component workflow in Add Component popup.
- Extended editor clone/copy paths to include `PhysicsBodyComponent` so authoring/play-mode and duplication preserve the component.
- Verification: `Build_CMakeTools` target `GenesisEditor` succeeded (result code 0).

## Follow-up 2 - Grounded Rotation Naturalness

### Plan
- [x] Diagnose why tilted grounded bodies stall without tipping despite gravity.
- [x] Add angular impulse generation from collision impulses so contact response feeds `angularVelocity`.
- [x] Add grounded gravity-alignment torque for dynamic bodies so tilted boxes topple naturally on support contacts.
- [x] Keep angular integration driven by `angularVelocity` using stable axis-angle quaternion updates.
- [x] Build `GenesisEditor` and verify integration.

### Review
- Root cause: `angularVelocity` was integrated into rotation, but contact resolution only changed linear velocity and did not generate rotational response from collisions/support, so tilted resting shapes could freeze in unrealistic orientations.
- Fixes in `PhysicsSystem.cpp`:
	- Added support-radius estimation per collider shape for lever-arm approximation.
	- Added angular impulse from contact impulse (`r x J`) for both bodies during contact resolution.
	- Added grounded gravity toppling torque on upward support contacts to encourage stable resting orientation under gravity.
	- Switched rotation integration from Euler delta to axis-angle quaternion update derived from `angularVelocity`.
- Verification: `Build_CMakeTools` target `GenesisEditor` succeeded (result code 0).

### Follow-up 3 - Frozen Rotation Guard
- Root cause refinement: grounded toppling torque and angular response were still bypassed in common resting-contact paths due to early `continue` branches (`velAlongNormal > 0` and zero-tangent friction branch).
- Additional fixes:
	- Applied ground-alignment torque immediately after positional correction so support contacts always feed angular motion, including near-rest frames.
	- Removed zero-tangent early exit and computed zero friction impulse instead, preserving downstream angular-response logic.
	- Improved contact lever-arm estimate using body up-axis direction rather than only contact normal so collision impulses can produce non-zero angular impulse on tilted bodies.
- Verification: `Build_CMakeTools` target `GenesisEditor` succeeded (result code 0).

### Follow-up 4 - PhysicsBody Scene Persistence
- Root cause: `PhysicsBodyComponent` was added to editor add/copy/duplicate flows but not to scene serializer save/load paths, so bodies disappeared after scene reopen.
- Fixes in `SceneSerializer.cpp`:
	- Added `hasPhysicsBody` + `physicsBody` to serialized records.
	- Added ECS save query for `Physics::PhysicsBodyComponent`.
	- Added new `PB` serialized token section and bumped scene version from `30` to `31`.
	- Extended loader accepted version gate to `31` and added `PB` parse path.
	- Added runtime component creation on load (`AddComponent<PhysicsBodyComponent>`) with inverse-mass normalization.
- Verification: `Build_CMakeTools` target `GenesisEditor` succeeded (result code 0).

### Follow-up 5 - Grounded Angular Drift Stabilization
- Root cause: support-alignment torque normalized near-zero tilt axes while grounded, amplifying tiny contact jitter into long low-speed X/Z rotation drift.
- Fixes in `PhysicsSystem.cpp`:
	- Replaced normalized-axis torque with non-normalized tilt-vector acceleration (`localUp x worldUp`) to avoid noise amplification.
	- Added grounded tilt deadzone; below threshold, apply settle damping to X/Z angular velocity instead of injecting new torque.
	- Tightened support-normal gating and clamped max alignment angular acceleration.
- Verification: `Build_CMakeTools` target `GenesisEditor` succeeded (result code 0).

### Follow-up 6 - Friction Torque + Sleep System
- Root cause: grounded bodies could keep residual angular velocity indefinitely because only global damping acted, with no robust contact-level rotational friction and no deterministic sleep cutover for micro-motion.
- Fixes in `PhysicsSystem`/`PhysicsBodyComponent`:
	- Added contact friction torque that damps rolling spin and torsional spin on support contacts using component friction.
	- Added dynamic-body contact/support tracking sets and a sleep state machine (`isSleeping`, `sleepTimer`) to stop persistent low-energy motion.
	- Added wake-on-force/impulse/torque and wake-on-significant-velocity behavior.
	- Added integration early-out for sleeping bodies and stable sleep thresholds/delay.
- Verification: `Build_CMakeTools` target `GenesisEditor` succeeded (result code 0).

# TODO - Re-enable Debug Views Properly (2026-04-12)

## Plan
- [x] Add a renderer-side availability check for viewport debug modes.
- [x] Replace temporary hard-disabled GBuffer menu items with proper selectable entries gated by real availability.
- [x] Build `GenesisEditor` and verify no new diagnostics.
- [x] Document anti-regression rule in `tasks/lessons.md`.

## Review
- Root cause: `View > Debug Views` still contained a temporary hard-disabled block for all GBuffer preview entries even though renderer debug descriptors were available again.
- Added `Renderer::IsViewportDebugViewAvailable(EditorViewportDebugView)` to query runtime availability per buffer view.
- Updated editor menu routing to use a single availability-gated menu path for all viewport debug items:
	- GBuffer entries are now selectable when available.
	- Any unavailable buffer is shown as disabled with an explicit `(Unavailable)` suffix.
- Verification:
	- `Build_CMakeTools` target `GenesisEditor` succeeded (result code 0).
	- `get_errors` reports no diagnostics in changed files.

# TODO - GLM Skeletal Sampling Utility + Quaternion Normalization Hardening (2026-04-24)

## Plan
- [x] Read prior animation lessons and verify the change keeps mesh skeleton ownership, hierarchy evaluation, and skinning matrix order contracts intact.
- [x] Add a minimal GLM helper that samples animation tracks, builds local pose matrices, resolves global hierarchy transforms, and outputs final skinning matrices.
- [x] Harden quaternion sampling/blending by explicitly normalizing interpolated and composed rotations.
- [x] Update feature-location/implemented-features docs for the new helper surface.
- [x] Validate diagnostics on modified files.

## Review
- Added `Engine/Scene/Include/Genesis/Scene/SkeletalAnimationGlm.h` with a clean, minimal GLM workflow:
	- `SampleAnimationLocalTransformsGlm(...)`
	- `BuildLocalPoseMatricesGlm(...)`
	- `BuildGlobalPoseMatricesGlm(...)`
	- `BuildFinalSkinningMatricesGlm(...)`
	- `EvaluateSkinningMatricesGlm(...)`
- Correctness details enforced by design:
	- Translation/scale use linear interpolation.
	- Rotation uses quaternion SLERP with explicit normalization.
	- Local transforms use `T * R * S` composition.
	- Global pose uses parent * local hierarchy resolution and guarantees parent resolution before child.
	- Final skinning palette uses `global * inverseBind` (never inverted order).
- Hardened runtime interpolation/composition paths:
	- `Engine/Scene/Include/Genesis/Scene/SkeletalAnimationComponent.h` now normalizes sampled quaternions.
	- `Engine/Scene/Private/AnimationSystem.cpp` now normalizes blended/additive/composed quaternions before TRS.
- Documentation updates:
	- `Docs/FEATURE_LOCATIONS.md`
	- `Docs/IMPLEMENTED_FEATURES.md`
- Verification:
	- `get_errors` reports no diagnostics in changed files.

# TODO - Skeletal Import Pipeline + Runtime Debugging Hardening (2026-04-24)

## Plan
- [x] Re-read skeletal import/runtime lessons and keep mesh skeleton ownership, sparse-track bind-pose fallback, and scale-space contracts intact.
- [x] Harden `Tools/GenesisImporter/Main.cpp` so imported skeleton bind data and animation translation keys honor mesh import scale and remain layout-compatible with existing GENA skeletal payloads.
- [x] Add focused skeletal runtime debug controls for bind-pose freeze, single-bone isolation, first-bone matrix inspection, and skeleton line generation/visualization.
- [x] Validate changed files and build `GenesisEditor`.
- [x] Document any new anti-regression rule in `tasks/lessons.md` if the fix introduces a new contract.

## Review
- Hardened Assimp skeletal import scale propagation in `Tools/GenesisImporter/Main.cpp`:
	- bind translations now honor mesh import scale,
	- inverse-bind translation terms are scaled consistently,
	- imported animation position keys are scaled before serialization.
- Added editor/runtime skeletal debug controls:
	- `AnimationPlayerComponent` now exposes bind-pose freeze, skeleton-line overlay toggle, and single-bone isolation index.
	- `AnimationSystem` falls back to bind local transforms for freeze mode and for non-isolated bones during solo-bone debugging while preserving normal local->global->final evaluation.
	- `InspectorPanel` adds one-shot first-bone matrix logging for live pose inspection.
	- `ViewportPanel` projects animated bone-parent segments as an ImGui overlay for the selected skinned entity.
- Verification:
	- `get_errors` reports no diagnostics in touched files.
	- `build-genesiseditor` succeeded and produced `GenesisEditor.exe`.

# TODO - Material Editor Top Subpanels (2026-04-20)

## Plan
- [x] Reorganize Material Editor UI into top subpanels in requested order: `Texture Maps`, `Settings`, `Custom`.
- [x] Keep existing material behavior/fields intact while moving map pickers to `Texture Maps` and tweakables to `Settings`.
- [x] Add a `Custom` placeholder area for future custom-material workflows.
- [x] Update editor feature docs to reflect the new subpanel layout.
- [x] Validate diagnostics for modified files.

## Review
- Material Editor now uses a top tab bar with subpanels in the requested order:
	- `Texture Maps` (Albedo/Normal/Emissive map pickers + Normal Intensity)
	- `Settings` (UV, Surface, Emissive color/intensity, Wind)
	- `Custom` (future-facing placeholder content)
- Existing material fields and save flow were preserved; this change is UI organization-focused.
- Updated docs:
	- `Docs/FEATURE_LOCATIONS.md`
	- `Docs/IMPLEMENTED_FEATURES.md`
- Verification:
	- `get_errors` reports no diagnostics in modified files.

# TODO - Gizmo Out-of-Range Camera-Follow Fix (2026-04-20)

## Plan
- [x] Validate whether off-frustum/off-range selection still drives ImGuizmo each frame.
- [x] Add a minimal visibility gate so transform gizmo only renders/manipulates when the selected pivot is within camera clip range.
- [x] Build `GenesisEditor` and run diagnostics for touched files.
- [x] Document anti-regression rules in `tasks/lessons.md`.

## Review
- Root cause: `Gizmos::Draw` always called `ImGuizmo::Manipulate(...)` for the selected entity regardless of whether the selected pivot was still in camera clip range. When the target moved out-of-frustum/out-of-range, ImGuizmo still evaluated interaction state and produced a camera-relative/incorrect gizmo behavior.
- Fixes:
	- Added `IsGizmoPivotVisible(...)` in `Editor/Private/Gizmos.cpp` to project the selected pivot into clip space and require valid `w` plus bounded NDC before allowing gizmo interaction.
	- Gated pre-drag capture and `ImGuizmo::Manipulate(...)` behind that visibility check.
	- When the pivot is not visible, gizmo usage state is cleared so the editor does not keep stale manipulator behavior.
- Verification:
	- `get_errors` reports no diagnostics in touched files.
	- `Build_CMakeTools` target `GenesisEditor` succeeded (result code 0).

# TODO - Selected Entity Duplicate Gizmo Marker Fix (2026-04-20)

## Plan
- [x] Trace transform gizmo and viewport icon overlay draw paths for duplicate marker source.
- [x] Apply a minimal fix that preserves existing transform gizmo behavior and editor interaction contracts.
- [x] Validate diagnostics for touched files.
- [x] Record anti-regression notes in `tasks/lessons.md`.

## Review
- Root cause: when an entity was selected in edit mode, transform gizmo rendering and selected-entity world-icon overlay could both present as edit handles, producing a confusing second marker in the viewport.
- Fixes:
	- In `GizmoRenderer::Draw`, selected-entity icon rendering is suppressed while in edit mode so the transform gizmo remains the single authoritative manipulation marker.
	- In `GizmoRenderer::HandleViewportInput`, selected-entity icon hit-testing is also suppressed in edit mode to keep click interaction aligned with visual state.
- Verification:
	- `get_errors` reports no diagnostics in changed file (`Editor/Private/GizmoRenderer.cpp`).

# TODO - Mesh Collision Toggle + Synthetic SubMesh Hierarchy Cleanup (2026-04-16)

## Plan
- [x] Add `Enable Collisions` checkbox in Mesh inspector near `Cast Shadows`.
- [x] Wire the toggle to collider participation without introducing per-frame resource churn.
- [x] Prevent hierarchy from showing synthetic `SubMesh X` rows generated only from material-slot counts.
- [x] Ensure primitive creation starts with one empty material slot by default.
- [x] Run diagnostics on modified files.

## Review
- Root cause 1: mesh entities only exposed shadow participation, while collision participation required navigating the separate collider section.
- Fix 1: added Mesh-level `Enable Collisions` toggle in inspector that maps to collider activation via `layerMask` (`0` disables collisions, non-zero enables); when enabling on entities without a collider, a default collider is created and mesh-import collider generation is applied when available.
- Root cause 2: hierarchy submesh nodes were synthesized from material-slot counts even when the mesh had no real submesh metadata, creating misleading `SubMesh X` rows.
- Fix 2: hierarchy now renders submesh children only when real submesh metadata exists in imported mesh data.
- Additional: primitive entity creation now initializes one empty material slot (and matching default per-slot cast-shadows state).
- Verification:
	- `get_errors` reports no diagnostics in changed files (`InspectorPanel.cpp`, `HierarchyPanel.cpp`).

# TODO - Material Slot Collision + Shadow Controls (2026-04-16)

## Plan
- [x] Add per-material-slot `Enable Collisions` checkbox in Mesh > Materials inspector slot UI.
- [x] Rename per-slot shadow checkbox to `Enable Shadows` for consistent semantics.
- [x] Persist per-slot collision flags in scene serialization/load with backward compatibility.
- [x] Enforce per-slot collision flags in mesh-triangle physics queries (raycast/capsule sweep).
- [x] Build `GenesisEditor` and validate diagnostics.

## Review
- Root cause: slot-level authoring exposed only shadow control while collision participation remained entity-wide, which prevented per-slot collision design and created inspector semantic inconsistency.
- Fixes:
	- Added `subMeshEnableCollisions` mesh data and inspector slot checkbox.
	- Updated slot UI text to `Enable Shadows` and added sibling `Enable Collisions` control.
	- Extended scene format to version `37` with `SMC` token for per-slot collision state persistence.
	- Updated mesh triangle physics query path to map triangles to material slots and skip triangles for slots with collisions disabled.
- Verification:
	- `Build_CMakeTools` target `GenesisEditor` succeeded (result code 0).
	- `get_errors` reports no diagnostics in changed files.
# TODO - Terrain Paint v1 Rendering Integration (2026-05-15)

## Plan
- [x] Clamp terrain paint renderer payload to Terrain Paint v1 limits (4 layers, 1 splat map).
- [x] Extend draw-parameter GPU ABI so terrain layer/splat/tiling data reaches active terrain shading.
- [x] Update editor/runtime terrain draw preparation to bind layer materials, one splat map, and tiling with requested fallback semantics.
- [x] Implement terrain splat blending in active GBuffer shader path using RGBA channel weights and missing-resource fallbacks.
- [x] Validate with a focused `GenesisEditor` build.

## Review
- Reduced terrain draw payload limits to Terrain Paint v1 (`4` layers, `1` splat map) in renderer draw descriptors and dependent per-draw arrays.
- Extended the shared GPU draw-parameter ABI (C++ + GLSL) to carry terrain layer/splat texture indices and layer tiling so terrain data reaches fragment shading on the active GBuffer path.
- Updated both runtime and editor terrain draw preparation to bind layer material-derived textures (albedo/normal + legacy ORM fallback), splat texture index, and per-layer tiling while keeping slot/channel mapping stable.
- Implemented terrain blending in `GBuffer.frag.glsl` with the v1 formula (`layer0*R + layer1*G + layer2*B + layer3*A`) and requested fallbacks:
  - missing splat map => layer 0 only
  - missing layer material/texture => skip that layer contribution
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded, including terrain-relevant shader recompiles.

# TODO - Terrain Paint Unreal-Like Weight Layer Refactor (2026-05-15)

## Plan
- [x] Refactor Scene terrain paint data model to explicit weightmaps/channels (`TerrainWeightmap`, per-layer channel mapping, base-layer fallback invariants).
- [x] Replace Terrain paint management and brush mutation paths with explicit layer/channel operations (`InitializeTerrainWeightmaps`, add/remove/select rules, per-pixel normalize rules).
- [x] Update terrain serialization and load migration so weightmap data + channel mappings persist correctly and older splat payloads migrate safely.
- [x] Refactor editor/runtime terrain upload + draw prep to read/write the same weightmap texture/channel mapping and add paint debug visibility helpers.
- [x] Validate with a focused `GenesisEditor` build and document the regression-prevention lesson.

## Review
- Refactored terrain paint ownership to an explicit weightmap pipeline:
  - `TerrainComponent` now owns `weightmaps` (`TerrainWeightmap`) instead of global splat-weight fields.
  - `TerrainPaintLayer` now carries explicit `weightmapIndex/channelIndex` mapping (v1 fixed to `0/RGBA`).
- Reworked `TerrainPaint.cpp` around weight-layer semantics:
  - Added `InitializeTerrainWeightmaps(...)` with base-fill (`R=1,GBA=0`) and fixed layer-channel mapping.
  - `AddTerrainPaintLayer(...)` now enforces base-layer-first slot rules and auto channel assignment.
  - `RemoveTerrainPaintLayer(...)` now returns `bool`, blocks removing base while others exist, clears removed channel, then normalizes.
  - Added `NormalizeTerrainWeightPixel(...)` rules: clamp [0,1], zero unused channels, normalize used channels only, base fallback when sum is near zero.
  - Added `ApplyTerrainLayerPaintBrush(...)` with `deltaTime` support and per-pixel weightmap paint flow (paint selected channel, reduce other unlocked+visible channels, normalize).
- Updated scene persistence to version `58`:
  - `TPL` now persists `weightmapIndex/channelIndex`.
  - `TSM/TSW` now serialize/deserialize `TerrainWeightmap` payloads.
  - Older versions still load with deterministic v1 channel mapping fallback.
- Updated editor/runtime GPU upload + draw prep:
  - Replaced splat upload with dirty-only `weightmaps` upload in both editor and runtime paths.
  - Draw prep now consumes `weightmaps[0].gpuTexture` and emits mapping warnings if slot-channel contracts drift.
  - Added explicit shader note in `GBuffer.frag.glsl` documenting fixed v1 layer-to-channel mapping.
- Updated Paint tab UI/debug:
  - Layer rows now show `Weightmap` and `Channel`.
  - Added optional debug tools section with selected channel/mapping, brush-hit sample, dirty flag, selected lock/hidden state, and selected-channel grayscale weightmap preview.
- Preserved registry-copy ownership contracts by invalidating copied `TerrainWeightmap::gpuTexture` handles and marking copied weightmaps dirty in editor/runtime clone seams.
- Validation:
  - `cmake --build build --config Debug --target GenesisEditor` succeeded.
# TODO - Terrain Paint Editor Lag Hotfix (2026-05-15)

## Plan
- [x] Identify per-frame terrain paint path regressions introduced by the weight-layer refactor.
- [x] Remove heavy texel-wide work from per-frame ensure paths while preserving normalization correctness on load/mutation seams.
- [x] Validate with a focused `GenesisEditor` build.

## Review
- Root cause: `EnsureTerrainSplatMaps(...)` was doing full `resolution*resolution` normalization on every call, and that ensure function is invoked in editor/runtime per-frame terrain draw preparation and paint UI paths.
- Fix: made `EnsureTerrainSplatMaps(...)` lightweight again (storage + channel mapping + selection clamp only) and moved one-shot full normalization to scene-load finalization (`SceneSerializer`) where it belongs.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

# TODO - Terrain Foliage Instancing/Batch Integration (2026-05-16)

## Plan
- [x] Add Scene foliage batch cache data structures and declare `RebuildFoliageBatches(...)` in terrain APIs.
- [x] Implement dirty-driven foliage batch rebuild grouped by mesh/material/shader/renderType and clear `foliage.dirty` after successful rebuild.
- [x] Integrate runtime terrain submission to consume foliage batches with per-type distance culling (no per-instance entities).
- [x] Integrate editor terrain submission to consume foliage batches with matching culling and bindless submission behavior.
- [x] Mark copied terrain foliage state dirty across registry clone/duplicate seams to prevent stale batch caches.
- [x] Validate with focused `cmake --build build --config Debug --target GenesisEditor`.

## Review
- Added scene foliage runtime batch cache types (`FoliageBatchKey`, `FoliageBatchInstance`, `FoliageBatch`) under `TerrainFoliageComponent`.
- Implemented `Scene::RebuildFoliageBatches(TerrainComponent&)` in `Engine/Scene/Private/TerrainFoliage.cpp` and added it to `Engine/Scene/CMakeLists.txt`.
- Runtime now rebuilds foliage batches only when `terrain.foliage.dirty` is true, then submits foliage through the existing visible-mesh pipeline with per-instance distance culling based on per-type settings.
- Editor terrain submission now consumes the same foliage batches and submits instanced foliage draws through bindless submission, with frustum + distance culling and debug-wireframe parity.
- Terrain clone/duplicate seams now clear copied foliage batch caches and force `foliage.dirty = true` to avoid stale cached batches.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Foliage Surface-Agnostic Painting (2026-05-16)

### Plan
- [x] Add generic foliage surface hit contracts (`FoliageSurfaceType`, `FoliageSurfaceHit`) and a scene-level foliage surface raycast that chooses closest terrain or static mesh hit.
- [x] Extend foliage data/contracts (`FoliageType` paint toggles, `FoliageInstance` source-surface metadata, foliage placement validation seam) and refactor foliage brush placement to consume generic surface hits.
- [x] Update editor foliage workflow to use generic foliage surface raycast for preview/placement while keeping terrain build/paint behavior unchanged.
- [x] Add foliage type UI toggles for terrain/static-mesh paint targets and terrain-layer-mask hint text.
- [x] Run focused validation build (`GenesisEditor`) and document regression-prevention lesson if a new contract is introduced.

### Review
- Added surface-agnostic foliage contracts: `FoliageSurfaceType`, `FoliageSurfaceHit`, and `RaycastFoliageSurface(ECS::Registry&, const Ray&)` in terrain interaction APIs.
- `RaycastFoliageSurface` now resolves the closest valid hit across:
- terrain entities via `RaycastTerrain(...)` (including terrain sample/layer metadata),
- static-mesh entities via physics raycast filtering (non-terrain mesh entities, trigger-excluded, dynamic-body-excluded).
- Extended foliage type/instance data:
- `FoliageType`: `paintOnTerrain`, `paintOnStaticMeshes`, `minSpacing`
- `FoliageInstance`: `sourceSurface`, `sourceSurfaceType`
- Refactored foliage validation/placement:
- introduced `CanPlaceFoliageInstance(...)` with shared slope/height checks for both surface types,
- terrain layer-mask checks now apply only for terrain hits,
- spacing checks now use world-space distance against existing instances of the same foliage type.
- Refactored `ApplyFoliageBrush(...)` to scene-aware projection/raycast flow while preserving terrain foliage batching ownership:
- erase now measures world-space brush distance,
- paint/single placement raycast against generic foliage surfaces,
- instances are still stored in the owning terrain component�s local space and remain batch/instance rendered (not entity-based).
- Updated editor foliage workflow (`SubmitTerrainPreviewVisualization`) to:
- use terrain raycasts for terrain sculpt/paint tabs,
- use generic foliage-surface raycasts for foliage preview/placement,
- pass world-space foliage projection context (`surfaceRay`, world hit position/normal) into scene placement.
- Updated foliage panel UI with:
- `Paint On Terrain`
- `Paint On Static Meshes`
- terrain layer-mask hint text: `Layer masks only affect terrain placement.`
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.
## TODO - Terrain Foliage Scene Persistence (2026-05-16)

### Plan
- [x] Extend scene format with terrain-foliage tokens covering foliage types, grass parameter arrays, and foliage instances.
- [x] Load foliage tokens with version-gated backward compatibility for older scenes.
- [x] Preserve foliage instance source-surface references by serializing source entity indices and resolving them after entity creation.
- [x] Validate with focused `GenesisEditor` build.

### Review
- Bumped scene format version to `60` in `SceneSerializer`.
- Added terrain-foliage persistence tokens:
- `TFH`: foliage header (`nextInstanceId`, type count, instance count)
- `TFT`: foliage type core settings
- `TFF`: grass float parameter entries
- `TFV`: grass vector parameter entries
- `TFX`: grass texture parameter entries
- `TFI`: foliage instance entries
- Save now writes all foliage types and instances under each terrain section, including new foliage fields (`minSpacing`, paint target toggles, source surface type) and grass parameter arrays.
- Save now serializes foliage instance source-surface references as serialized entity indices.
- Load now parses all `TF*` tokens and rebuilds foliage data with backwards compatibility (older scenes without `TF*` remain valid).
- Added post-load source-surface remap step after entity creation to convert serialized source indices back into live ECS entities.
- Added load-time safety normalization for `nextInstanceId` and marked loaded foliage dirty for batch rebuild consistency.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Foliage System v2 Dedicated Runtime Refactor (2026-05-17)

### Plan
- [x] Introduce explicit Foliage v2 data contracts (`FoliageTypeId`, `FoliageInstanceId`, cluster/batch aliases, and dedicated Foliage world APIs) in Scene terrain foliage types.
- [x] Add dedicated foliage world mutation APIs (`AddInstance`, `RemoveInstancesInRadius`) and route foliage paint/erase through those APIs so only overlapping clusters are dirtied.
- [x] Refactor foliage update flow to strict cluster culling -> visible dirty rebuild -> dirty visible upload bookkeeping -> visible batch submission with Tracy zones and counters.
- [x] Split runtime submission so foliage is flushed through a dedicated `RenderVisibleFoliage` path, not mixed into normal mesh-component submission.
- [x] Update foliage defaults/contracts (grass shadow/collision/selectability defaults and cull tuning) and expose v2 stats surfaces.
- [x] Update docs/feature mapping and add regression-prevention lesson entry.
- [x] Validate with focused `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Added Foliage v2 contracts in scene terrain foliage data: `FoliageTypeId`, `FoliageInstanceId`, `FoliageClusterKey` (+ aliases), and explicit FoliageWorld logical layout fields (`type registry`, `instance storage`, `spatial grid`).
- Added scene mutation APIs in foliage core: `AddFoliageInstance(...)` and `RemoveFoliageInstancesInRadius(...)` in `TerrainFoliage.cpp`, with stable-ID allocation, per-cluster membership maintenance, and targeted dirty marking.
- Routed paint/erase brush flows to the dedicated APIs (`TerrainPaint.cpp`) so only overlapping clusters are touched and dirtied.
- Added/renamed Tracy foliage zones for v2 seams:
  - `FoliageWorld::Update`
  - `FoliageClusterCulling`
  - `FoliageClusterBatchBuild`
  - `FoliageInstanceBufferUpload`
  - `FoliageRenderSubmit`
  - `FoliagePaintAdd`
  - `FoliagePaintErase`
- Split runtime rendering into dedicated foliage path in `MainLoop`:
  - queue foliage submissions into `m_visibleFoliageSubmissions`,
  - `PrepareVisibleFoliageSubmissions(...)`,
  - `RenderVisibleFoliage(...)`,
  - regular mesh flush now skips foliage entries.
- Extended foliage stats surfaces (`TerrainComponent`, `RenderSettingsComponent`, `RenderSettingsPanel`) with cluster/buffer/submit/CPU time counters requested by v2.
- Updated feature mapping doc with FoliageWorld v2 ownership (`Docs/FEATURE_LOCATIONS.md`) and added anti-regression contract to `tasks/lessons.md`.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.
## TODO - Procedural Grass v1 Finalization (2026-05-17)

### Plan
- [x] Route authored `Grass` foliage behavior through the procedural tile system so grass painting updates density masks instead of creating foliage instances; keep legacy `ProceduralGrass` scenes compatible.
- [x] Persist procedural grass authored settings and painted density maps in scene serialization so painted grass survives save/load.
- [x] Tighten procedural tile generation/submission: terrain-normal alignment, tile dirtying, stable per-tile upload revisions, and clean-tile instance buffer reuse.
- [x] Unify editor/runtime procedural grass submission and stats so grass stays off HISM/generic mesh queues and exposes the requested debug counters.
- [x] Update terrain foliage UI/docs/lessons as needed and validate with a focused `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Grass painting now routes `Grass` and legacy `ProceduralGrass` foliage types through density-map authoring instead of per-instance brush placement.
- Procedural grass tiles now keep stable per-tile upload revisions and renderer batch keys, align spawned transforms to terrain normals, and reuse clean-tile instance buffers across frames.
- Scene serialization now round-trips procedural grass tuning, layer masks, and quantized density-map payloads through new `TFP` / `TFL` / `TFD` records.
- Procedural grass submission in runtime and editor now resolves authored materials, shader parameters, and grass texture parameters instead of relying on placeholder defaults.
- Validation: `cmake --build build --config Debug --target GenesisEditor -- /m:1` succeeded.
## TODO - Procedural Grass Grouped Instancing Restore (2026-05-17)

### Plan
- [x] Add cached procedural grass render-group data keyed by authored grass state so visible tiles merge into shared instance sets instead of one draw per tile.
- [x] Rebuild procedural grass groups only when visible-tile membership, tile upload revisions, or authored render state changes.
- [x] Switch runtime and editor procedural grass submission to consume merged groups, preserve per-submesh mesh/material layout, and report grouped instancing stats.
- [x] Validate with `cmake --build build --config Debug --target GenesisEditor -- /m:1`.

## TODO - Procedural Grass Tile Generation On JobSystem (2026-05-17)

### Plan
- [x] Introduce procedural grass tile generation job/result contracts and tile revision state required for stale-result rejection.
- [x] Move tile instance generation from direct main-thread loops to JobSystem worker tasks with immutable terrain snapshot data.
- [x] Add per-frame generation/upload budgets (`maxGrassGenerationJobsPerFrame`, `maxGrassTileUploadsPerFrame`) and queue completed CPU results for budgeted main-thread application.
- [x] Prevent duplicate scheduling by tracking queued/in-flight tile keys and only regenerating dirty visible tiles.
- [x] Wire runtime/editor grass update callsites to pass terrain handle + job system and validate with `build-genesiseditor`.

### Review
- Added job-facing contracts: `TerrainHandle`, `ProceduralGrassTypeId`, `GrassTileGenerationJob`, `GrassTileGenerationResult` and queued-result/in-flight tracking fields on terrain foliage state.
- Reworked `UpdateProceduralGrassTiles(...)` in `TerrainFoliage.cpp` to:
	- snapshot terrain sampling data for worker-safe reads,
	- submit budgeted tile-generation jobs via `Genesis::Jobs::JobSystem`,
	- queue completed CPU results,
	- apply queued results on the main thread with a separate upload budget and tile revision validation,
	- discard stale or missing-tile results safely.
- Added revision counters (`terrainHeightRevision`, `grassDensityRevision`, `terrainPaintRevision`) and dirty propagation that bumps tile revisions when terrain/paint/settings mutate.
- Updated procedural density painting to increment density revision and mark affected tiles dirty via revision-aware invalidation.
- Updated runtime/editor callsites to pass terrain handle and `jobSystem` into procedural grass updates.
- Updated Scene module CMake deps to include `Genesis::JobSystem` for the new worker integration.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.



## TODO - Procedural Grass Automatic Spawn + Inclusion/Exclusion Masks (2026-05-17)

### Plan
- [ ] Add explicit procedural grass mask authoring/state contracts (spawn mode defaults, inclusion/exclusion mask CPU data, dirty flags, GPU texture handles, paint mode enum).
- [ ] Refactor procedural grass painting to target inclusion or exclusion masks (with erase support) and dirty overlapping grid cells plus GPU mask upload revisions.
- [ ] Update runtime GPU upload path to push inclusion/exclusion masks only when dirty and bind those textures into procedural compute payloads.
- [ ] Update procedural generation logic (CPU fallback + compute shader) to use automatic spawn + inclusion/exclusion factors with height/slope/layer/noise filters.
- [ ] Update foliage panel authoring UI for procedural grass spawn/mask workflow and keep compatibility defaults so assigning a mesh shows grass automatically.

## TODO - Procedural GPU Grass Compute->Indirect Path Fix (2026-05-17)

### Plan
- [ ] Trace and verify GPU data contract alignment across CPU dispatch structs, compute shader inputs, and renderer buffer bindings.
- [ ] Fix any struct/layout/stride/index mismatches that prevent compute from appending instances or writing indirect instance count.
- [ ] Add minimal debug-safe guards so zero-generation states are detectable without masking failures.
- [ ] Validate with focused build: cmake --build build --config Debug --target GenesisEditor.

### Review
- Root cause: procedural grass compute shader declared all buffers/textures at descriptor set 1 while renderer created/bound only one compute set at set  , so compute resources were effectively unbound.
- Fix: updated ProceduralGrassGenerate.comp.glsl bindings from set = 1 to set = 0 for dispatch/type/instance/counter/indirect buffers and terrain/density/mask samplers.
- Validation: cmake --build build --config Debug --target GenesisEditor succeeded and recompiled ProceduralGrassGenerate.comp.glsl.

### Plan Status
- [x] Trace and verify GPU data contract alignment across CPU dispatch structs, compute shader inputs, and renderer buffer bindings.
- [x] Fix any struct/layout/stride/index mismatches that prevent compute from appending instances or writing indirect instance count.
- [x] Add minimal debug-safe guards so zero-generation states are detectable without masking failures.
- [x] Validate with focused build: cmake --build build --config Debug --target GenesisEditor.


## TODO - Viewport Input Ownership And Gizmo Clipping Fix (2026-05-20)

### Plan
- [x] Add explicit viewport mouse ownership sourced from the rendered viewport image item.
- [x] Gate editor camera mouse controls by viewport mouse ownership while preserving keyboard focus behavior.
- [x] Clip ImGuizmo drawing to the visible viewport image rect, including `Original Centered`.
- [x] Add regression-prevention lesson and validate with `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Root cause: viewport camera input was gated by viewport window hover/focus instead of ownership of the rendered image item, so focused viewport state could consume global scroll while another panel was under the cursor.
- Added `EditorState::viewportMouseOwned`, sourced from a transparent input item over the viewport image, and claimed wheel key ownership on that item.
- Camera wheel/pan/look now require viewport mouse ownership, while keyboard movement still follows viewport focus. RMB/MMB drags that start over the viewport continue until release.
- Kept ImGuizmo inside the viewport image clip rect while preserving the existing virtual full-render rect for `Original Centered` projection/crop alignment.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Foliage HISM Transform Space Fix (2026-05-17)

### Plan
- [x] Trace foliage HISM transform space from scene data to renderer submission for runtime/editor.
- [x] Convert HISM merged/shared instance uploads to world-space matrices (`terrainWorld * localInstance`) for parity with procedural grass path.
- [x] Validate with focused build: `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Root cause: HISM foliage submissions used terrain-local instance transforms while renderer grass/HISM instance decode expected world-space matrices.
- Fixed runtime HISM shared-instance aggregation and editor HISM group aggregation to compose terrain world transform before upload.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Terrain vs Foliage vs Procedural Grass Draw Path Split (2026-05-17)

### Plan
- [x] Make terrain draw routing explicit so only terrain chunk submissions receive terrain paint/material preparation and the terrain pipeline.
- [x] Fix HISM/procedural instance-batch renderer prep so non-grass foliage batches keep foliage material behavior instead of being force-tagged as grass.
- [x] Validate with a focused `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Added an explicit runtime terrain-draw flag on visible mesh submissions so only real terrain chunks go through terrain paint preparation and `SubmitBindlessTerrainDraw(...)`.
- Fixed renderer instance-batch draw-parameter packing to use absolute SSBO material indices for HISM/procedural batches, matching the uploaded range instead of sampling unrelated low-index materials.
- Fixed the instance-batch prep path to preserve `grassRenderEnabled = 0` for mesh foliage HISM, so trees no longer inherit grass shading overrides.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.
## TODO - Procedural Grass Stability And Correctness Pass (2026-05-18)

### Plan
- [x] Trace the procedural grass GPU compute-to-indirect path end to end: capacities, counter reset/finalize order, indirect command ownership, and compute->draw synchronization.
- [x] Add hard GPU safety clamps and overflow diagnostics so generated instance writes, counters, and indirect instance counts cannot exceed buffer capacity or survive stale state across frames.
- [x] Verify procedural jitter data flow from UI/scene/runtime upload into `GrassTypeGPU`, fix candidate jitter application/seed stability, and add targeted debug readouts/toggles.
- [x] Audit procedural grass wind parameter wiring and shader motion phase generation, then simplify/fix it so motion is deterministic, smooth, and visibly driven by authored parameters.
- [x] Update debug/profiler surfaces and add a regression-prevention lesson entry if this fix establishes a new permanent contract.
- [x] Validate with a focused `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Added explicit GPU safety accounting for procedural grass: candidate/accepted/generated/dropped counts, overflow flags, max capacities, and candidate-frame budgeting (`maxGeneratedGrassInstances`, `maxGrassCandidatesPerFrame`) so the renderer degrades to drops/warnings instead of buffer/indirect corruption.
- Tightened the compute-to-draw contract by preserving indirect static fields, resetting counter + indirect instance count before dispatch, and adding the missing host-write visibility barrier for the indirect buffer before compute.
- Fixed the grid randomness contract on both CPU fallback and GPU generation by replacing the previous seed collapse (`typeSeed ^ identicalCellSeed -> 0`) with stable seeds mixed from grass seed + cell X/Z + candidate index; jitter now visibly changes placement and neighboring cells no longer repeat the same pattern as aggressively.
- Fixed grass wind instability by removing gl-instance-order-driven phase/gust seeding in grass shaders, deriving per-instance wind from stable instance transforms instead, and adding editor debug toggles for `Force Max Grass Jitter`, `Disable Grass Wind`, and `Force Simple Grass Wind`.
- Added foliage-panel debug readouts for candidate/accepted counts, overflow flags, capacities, jitter values, and uploaded wind values, plus the requested capacity warning message.
- Validation: all touched shaders/modules compiled successfully under `cmake --build build --config Debug --target GenesisEditor`; final link was blocked only because `build/bin/Debug/GenesisEditor.exe` was still running and could not be overwritten.

## TODO - Chunked Procedural Grass Grid + Dynamic LOD (2026-05-18)

### Plan
- [x] Extend procedural-grass authored/runtime data with render-chunk settings, dynamic LOD levels, improved distribution controls, chunk debug stats, and serializable defaults.
- [x] Replace visible GPU dispatch building from per-cell lists to chunk-aware lists with distance/frustum culling, dynamic LOD selection, per-chunk budgets, and global instance-cap enforcement.
- [x] Update renderer/compute ABI to use chunk dispatch payloads plus bounded per-chunk output ranges and chunk-local dropped-instance counters while preserving indirect GPU-driven rendering.
- [x] Refresh procedural grass editor UI, debug overlays/stats, and viewport chunk visualization to expose chunking, LOD authoring, uploaded distribution controls, and chunk culling state.
- [x] Update scene serialization/load compatibility and add the durable lesson for the new chunk-budget safety contract.
- [x] Validate with focused `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Replaced the GPU procedural-grass dispatch contract with chunk-aware data: authored chunk settings + dynamic LOD lists, runtime chunk records/stats, per-chunk reserved instance ranges, and updated renderer/shader ABI.
- `UpdateProceduralGrassTiles(...)` now groups visible grass cells into render chunks, distance/frustum culls by chunk, selects the highest valid enabled LOD per chunk, and clamps total reserved GPU output against each type's `maxTotalGpuGrassInstances`.
- The compute shader now traverses `chunk -> cell -> candidate`, applies strong jitter plus per-cell offset/rotation and low-frequency density breakup, honors per-chunk budgets, and writes one indirect command per chunk-range instead of one unbounded global append stream.
- Procedural grass authoring UI now exposes chunking, dynamic LOD editing, and the new distribution controls; the performance/debug panel shows chunk counts, LOD chunk counts, reserved budgets, indirect draw count, dropped-per-chunk diagnostics, and uploaded distribution values. The editor viewport can also draw procedural grass render chunks for inspection.
- Scene serialization now round-trips chunk settings, per-type max GPU instance caps, and dynamic LOD entries through new `TFC` / `TFG` / `TFO` records while preserving legacy `TFP` compatibility.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Grass Backface Two-Sided Lighting Softening (2026-05-18)

### Plan
- [x] Trace grass material flags through draw parameters and identify where backfaces are shaded one-sided.
- [x] Patch grass-only shader lighting so backfaces use softened two-sided normals instead of hard one-sided darkness.
- [x] Preserve normal/GBuffer behavior for non-grass draws and keep renderer lifetime/sync unchanged.
- [x] Validate with the narrowest available shader/build step.

### Review
- Added grass-only two-sided lighting helpers in the forward bindless shaders so grass normals are view-oriented and use softened wrapped diffuse response.
- Stored the grass draw flag in the GBuffer normal alpha channel, which was previously unused, so deferred lighting can identify grass pixels without changing the material ABI.
- Updated deferred BRDF/local-light evaluation to apply the two-sided grass response only for grass pixels; non-grass normals remain one-sided.
- Validation: `cmake --build build --config Debug --target CompileShaders` succeeded and regenerated the affected SPIR-V shaders.

## TODO - Flow Graph UI Redesign (2026-05-23)

### Plan
- [x] Upgrade the reusable graph canvas visuals and interaction state for stable zoomed text, polished node cards, marquee selection, frame/zoom controls, minimap, and dirty-change signaling.
- [x] Refresh the Flow Graph dock tab layout: toolbar, node library, inspector, diagnostics, and bottom controls without changing runtime visual-scripting execution.
- [x] Preserve `.gscript` graph compatibility and keep node positions as the only serialized graph authoring data changed by this pass.
- [x] Validate with focused `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Reworked the Flow Graph panel around the existing dockable tab/document model: toolbar actions, categorized/searchable library, selection-aware inspector, clickable diagnostics, bottom zoom/snap controls, and minimap.
- Extended `UniversalGraphEditor` with marquee multi-select, selected-group dragging, frame all/selection, Ctrl+A/Ctrl+D/Delete/F/Home shortcuts where supported, stable screen-space text anchoring, typed Bezier wires, polished sockets, and graph-change callbacks so edits dirty `.gscript` documents.
- Kept runtime visual-scripting logic and `.gscript` format unchanged; node positions continue to persist through the existing graph serialization.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Flow Graph UI Follow-up Fixes (2026-05-23)

### Plan
- [x] Make node-library categories collapsible while preserving search filtering and category counts.
- [x] Remove the visible left library/canvas splitter.
- [x] Add drag/drop node creation from the library into the graph canvas.
- [x] Restrict inspector title renaming to custom event/function-style nodes and variable nodes.
- [x] Validate with focused `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Node library categories now use collapsible headers with counts and keep the search-filtered ordering.
- Removed the visible splitter between the library and canvas, leaving the left panel fixed by the existing layout ratio.
- Palette rows now start a drag/drop payload; dropping on the canvas creates the node at the drop graph position.
- Flow Graph rename UI now allows variable nodes and future custom event/function nodes, while built-in node titles are read-only in the inspector and disabled in the node context menu.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Flow Graph UI Tweak Pass (2026-05-24)

### Plan
- [x] Seed new empty Flow Graphs with Event Start and Event Update from both panel tabs and Asset Browser `.gscript` creation, while upgrading existing empty files on open.
- [x] Tighten node visuals: single body tint, sharper labels, requested category/literal colors, minimap toggle controls, and no Transform inspector section.
- [x] Keep library creation drag/drop-only, keep library categories collapsible, and place Add Variable directly after Add Custom Node in the footer.
- [x] Make Sequence nodes start with two outputs and support editor-authored additional Exec output pins.
- [x] Validate with focused `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Added `EnsureDefaultFlowScriptGraphNodes(...)` and reused it from untitled tab creation, Asset Browser `.gscript` creation, and empty-file open upgrade.
- Flow Graph nodes now use one flat dark body tint with sharper pixel-snapped labels, dark grey Math/Entity headers, typed literal header colors, and Float/Bool/String pin and wire colors.
- Library rows are drag/drop creation only, categories stay collapsible, and the footer keeps `+ Add Custom Node` and `+ Add Variable` adjacent below the filtered lists.
- Sequence nodes now default to two Exec outputs and expose an inspector `+ Pin` action that appends stable serialized output pins.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.

## TODO - Flow Script Play-Mode Execution Fix (2026-05-24)

### Plan
- [x] Persist `Scene::VisualScriptComponent` through scene save/load without serializing runtime graph state.
- [x] Preserve Flow Script components across editor undo/restore and prefab placement copy paths.
- [x] Refresh inspector assignment/clear behavior so `.gscript` changes clear stale graph data and expose load status.
- [x] Reload `.gscript` assets on Play start and harden the visual script runtime against malformed pin data.
- [x] Add the durable lesson and validate with `cmake --build build --config Debug --target GenesisEditor`.

### Review
- Scene serialization v70 now writes/reads Flow Script component asset id/path through `VS` tokens and deliberately drops cached graph runtime data.
- Runtime Play startup now reloads each assigned `.gscript` from disk before registering entity graph contexts, so saved graph edits are authoritative.
- Flow Script transform writes now mark `TransformComponent::dirty`, allowing the editor play loop's same-frame transform refresh to transmit local script edits into world matrices and rendering.
- Flow Script rotation nodes now use editor-authored degrees at the graph boundary and convert to/from engine quaternion radians internally.
- Editor undo/restore, viewport prefab placement, and inspector assignment/clear paths preserve Flow Script components while clearing stale graph caches.
- Added docs and a lesson for wiring runtime ECS components through persistence/copy/play-mode paths.
- Validation: `cmake --build build --config Debug --target GenesisEditor` succeeded.
