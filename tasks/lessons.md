## 🔴 CRITICAL RULES (ALWAYS APPLY)

---

### AssetLoader - Frame Job Pool Loads Must Complete Before Returning

WRONG:
Submitting asset file-read jobs to the frame `JobSystem` and keeping their counters pending across frames. `JobSystem::ResetPool()` invalidates previous job records at frame boundaries, so an asset request can lose its job and leave shutdown blocked forever in `AssetLoader::~AssetLoader()` waiting for a counter that can never complete.

CORRECT:
Asset loads submitted to the frame job pool must wait and integrate their result before `RequestLoad()` returns, or they must use a separate long-lived async backend whose work items are not reclaimed by frame `ResetPool()`.

RULE:
Never leave `AssetLoader` work pending across frame boundaries when it is backed by the frame `JobSystem`. Cross-frame asset streaming needs its own lifetime-managed queue, not the frame job pool.

---

### Scene/Transform - Hierarchy Evaluation Must Not Use Static Cross-Registry Buffers

WRONG:
Optimizing transform hierarchy evaluation with static `std::vector` lookup buffers and a whole-function `!anyDirty` early return. Static buffers can retain cross-registry state assumptions, violate engine container/lifetime rules, and the coarse early-out can skip hierarchy refresh work needed after editor/runtime registry transitions.

CORRECT:
Use per-call engine-owned containers for transform evaluation, key parent lookup by full `ECS::Entity`, and let the depth-ordered pass decide per-transform whether `dirty` or parent propagation requires recomputation.

RULE:
Transform hierarchy evaluation must be registry-local and full-entity keyed. Do not introduce static mutable lookup buffers or whole-evaluator dirty early-outs in the transform system.

---

### Editor - UndoRedoSystem Cannot Be Stored By Value in Vector Elements

WRONG:
Adding `UndoRedoSystem undoRedo{}` as a plain value member of a struct that is stored in a `std::vector` (e.g. `FlowGraphDocument`). UndoRedoSystem has deleted copy and no move operations (user-declared destructor + deleted copy = implicitly suppressed move). The vector cannot resize or move-insert documents.

CORRECT:
Store `std::unique_ptr<UndoRedoSystem> undoRedo = std::make_unique<UndoRedoSystem>();` in the document struct. unique_ptr is moveable, so the vector can grow and emplace without needing UndoRedoSystem to be copyable or moveable itself.

RULE:
Any non-copyable, non-moveable system member that must live inside a vector element must be wrapped in unique_ptr. Check for deleted copy ops (= delete) and user-declared destructors on large system classes before embedding them by value.

---

### Editor - Flow Graph and Animation Graph Undo Architecture

WRONG:
Capturing a "before" snapshot in BeforeGraphEditCallback but not having any safeguard against stale captures when a mutation is a no-op (e.g. Alt+click on a pin with no links). The pending snapshot leaks into the next real mutation, causing incorrect undo history.

CORRECT:
Reset m_undoHasPendingBefore to false at the START of DrawCanvas() each frame, before calling m_editor.Draw(). This discards any unclaimed snapshot from the previous frame. Since BeforeGraphEditCallback and GraphChangedCallback both execute inside the same Draw() call, a legitimate mutation will always complete its pair (capture → commit) within the same frame.

RULE:
For frame-synchronous undo capture (pre/post snapshot within the same frame's Draw call), always reset the "pending capture" flag at the start of the frame so no-op mutations do not corrupt the undo history. The reset is safe because real mutations pair their before/after capture within the same Draw() frame.

---



WRONG:
Applying an extra monitor-refresh sleep whenever VSync is enabled, regardless of swapchain present mode, and scheduling another full refresh delay after a frame that already missed the refresh interval. On high-refresh monitors this can compound render time plus sleep time and collapse a 180 Hz output toward half-rate or worse.

CORRECT:
Only apply explicit CPU refresh pacing for present modes that need it, such as mailbox. FIFO/FIFO_RELAXED are already presentation-engine paced. For mailbox pacing, sleep only when the renderer is ahead of the next refresh target; if a frame is already late, skip the sleep and resume pacing from the current frame boundary.

RULE:
VSync pacing is a present-mode contract. Never layer app-side frame sleeps on top of FIFO present, and never add a full refresh delay after a late mailbox frame.

---

### Scene/Transform - Parent Lookup Caches Need Full Entity Identity

WRONG:
Caching transform parent lookups by `ECS::Entity::index` only. After scene clone, reload, undo/redo, or entity reuse, a parent reference can share an index with a different generation, causing children such as skeletal mesh render children to inherit the wrong world transform or culling bounds.

CORRECT:
Any transform hierarchy cache that uses an index-addressed acceleration table must also store and compare the full `ECS::Entity` value before accepting a parent hit, and verify the cache slot belongs to the current evaluator call. Stale or generation-mismatched entries must be treated as missing parents.

RULE:
ECS entity identity is index plus generation. Transform parent caches must never resolve hierarchy links from index alone.

---

### Physics/Broadphase - Stable Worlds Must Reuse Candidate Lists

WRONG:
Rebuilding and deduplicating broadphase candidate pairs every fixed update, even when collider grid membership and simulation-body participation have not changed, and failing to refresh cached bounds/version when a collider moves inside the same grid cells.

CORRECT:
Keep collider world data and broadphase entity state current, but regenerate candidate pairs only when grid/global membership or simulation participation changes. When bounds change inside the same cells, update cached bounds/version immediately and only dirty global-pair filtering when global colliders are involved. Editor selected-only collider outlines should iterate selected entities directly instead of scanning every collider.

RULE:
Physics/editor hot paths must distinguish state refresh from candidate-list rebuilds. Unchanged broadphase membership reuses candidates, static/static pairs stay out of simulation candidates, and selected-only debug visualization must scale with selection count.

---

### Runtime/Flow Graph - Event Update Execution Must Be Cached And Bounded

WRONG:
Walking every graph node and rescanning all links/pins every frame to dispatch Event Update, while allowing exec chains to loop indefinitely. Cyclic update links or moderately sized graphs can make frame time spike abnormally.

CORRECT:
Build per-entity Flow Script runtime lookup tables when the graph is registered, dispatch cached event-node lists, resolve links/pins through cached maps, and cap each top-level exec dispatch with a logged budget guard.

RULE:
Flow Graph Event Update is a hot path. Runtime execution must avoid authored-graph linear scans where stable caches are available, and every per-frame exec chain must have a bounded step budget to prevent runaway cycles.

---

### Runtime/Flow Graph - Node Type Parsing Must Stay Out Of The Hot Path

WRONG:
Parsing Flow Script node type strings during Event Update by constructing full node metadata records, including owned strings and pin vectors. Even tiny math graphs can allocate repeatedly during play-mode execution.

CORRECT:
Resolve type-id strings with an allocation-free lookup, cache each node's parsed `FlowScriptNodeType` when the graph is registered, and execute runtime nodes from cached enum values.

RULE:
Flow Script runtime evaluation must not construct editor/authoring metadata in per-frame exec or value paths. Parse authored strings at load/register boundaries and keep hot-path dispatch enum-based.

---

### Scene/Flow Graph - Runtime Rotation Must Accumulate In Quaternion Space

WRONG:
Driving per-frame entity rotation by reading Euler angles, adding pitch/yaw/roll deltas, and writing Euler angles back through Flow Script every update. This reprojects accumulated orientation through a gimbal-prone display format and can destabilize Play Mode rotation.

CORRECT:
Store authoritative transform rotation as `Quat`, use quaternion delta nodes for runtime rotation, and normalize after repeated quaternion composition. Euler Flow Graph nodes are display/convenience boundaries only; convert Euler input once to a quaternion before applying it.

RULE:
Flow Graph rotation that can run every frame must use `Rotation`/quaternion pins or high-level quaternion-safe nodes such as Rotate Entity Around Axis, Add Local Rotation, or Add World Rotation. Warn on Event Update paths that feed Get Rotation Euler into Set Rotation Euler.

---

### Scene/Flow Graph - Rotation Pins Need Human Defaults And Stable Space Semantics

WRONG:
Editing `Rotation` pin defaults as raw quaternion X/Y/Z/W values while other rotation UI uses degrees, or letting unlinked `Local` pins mean different things on getter/math nodes than they mean on setter nodes. This makes valid quaternion nodes appear broken because defaults are authored in the wrong representation or evaluated in the wrong space.

CORRECT:
Keep `Rotation` pins stored as normalized quaternions, but present unlinked defaults as Euler degrees in Flow Graph UI. Treat unlinked transform-space `Local` pins as local by default across both getters and setters, and require an explicit linked false value for world-space evaluation.

RULE:
Flow Graph quaternion internals must stay quaternion-native, but authoring defaults must be degree-based and space defaults must be consistent across get/set/math nodes.

---

### Editor/Flow Graph - Pin-Drag Node Creation Must Mirror Link Compatibility

WRONG:
Showing every node in the pin-drag creation popup and then auto-linking only non-`Exec` exact pin matches. Users can pick nodes that cannot connect to the dragged pin, and exec-driven creation feels broken even when compatible exec pins exist.

CORRECT:
Build the pin-drag popup from exact opposite-direction pin compatibility, keep the results searchable and stably ordered, and auto-link the first pair accepted by `NodeGraph::CanCreateLink(...)`, including `Exec` pins.

RULE:
Flow Graph pin-drag node creation must reuse the same compatibility contract as authored links. Do not surface non-linkable node suggestions, and do not special-case `Exec` out of auto-link behavior.

---

### Editor/Terrain - Auto Placement Must Be Layer-Coherent And Dirty-Region Driven

WRONG:
Authoring independent auto placement rules on each manual terrain material layer and rebuilding all effective weights plus all grass tiles for every slider drag or small brush stroke.

CORRECT:
Author auto placement as its own layer with material slots evaluated in one pass, debounce parameter edits, rebuild only dirty effective-weight regions for brush-sized changes, and let renderer/foliage sample the shared effective weights.

RULE:
Terrain auto placement is a coherent layer-level generator, not competing per-manual-material rules. Sculpt/paint invalidation must stay regional, and procedural grass dirties should follow affected effective-weight regions instead of defaulting to full-terrain rebuilds.

---

### Editor/Viewport - Image Item Owns Mouse Input And Gizmo Clip Contract

WRONG:
Using viewport window hover/focus as mouse ownership for camera wheel/pan/look, or drawing ImGuizmo after
popping the visible viewport image clip rect. Hovered editor panels can leak wheel input into viewport camera movement,
and centered/cropped viewport modes can let gizmos draw over neighboring panels.

CORRECT:
Source viewport mouse ownership from a real input item covering the rendered viewport image, claim wheel keys on that
item, keep camera mouse controls gated by that ownership with an active-drag latch, and draw ImGuizmo while the
image-space clip rect is active.

RULE:
Viewport mouse input and viewport overlays must be image-rect owned. Window focus may gate keyboard camera input, but
wheel/mouse camera controls and ImGuizmo visibility must stay scoped to the rendered viewport image.

---

### Rendering/ProceduralGrass - Terrain Layer Exclusions Must Be Evaluated Before Inclusion Density

WRONG:
Treating procedural grass terrain layer masks as one include-only list, or applying excluded layers as soft weighted density after include blending. Excluded terrain paint can still spawn grass when an include layer also passes.

CORRECT:
Each procedural grass terrain layer mask must carry an Include/Exclude mode. Exclude masks hard-reject first when their sampled terrain weight reaches `Min Weight`; only surviving candidates evaluate Include masks through the authored blend mode.

RULE:
Procedural grass layer exclusions are vetoes, not density modifiers. CPU fallback and GPU compute generation must keep the same exclusion-first semantics.

---

### Rendering/ProceduralGrass - Chunk Activation Needs Hysteresis And Expanded Bounds

WRONG:
Using the same hard camera radius and tight chunk AABB for procedural grass chunk creation, frustum culling, and dispatch activation. Small camera or frustum changes near chunk edges can make chunks toggle active/inactive every frame.

CORRECT:
Keep procedural grass chunk records alive inside an expanded generation radius, load chunks at the render radius, unload them only after a hysteresis margin, and frustum-test padded chunk bounds.

RULE:
Procedural grass chunk activation must use separate generation/load/unload distances and conservative bounds. Do not collapse chunk lifetime, render distance, and culling bounds into one tight threshold.

---

### Rendering/ProceduralGrass - Chunk Culling Alone Cannot Define The Visible Grass Radius

WRONG:
Using circular chunk activation as the final grass visibility shape. Once a square render chunk is dispatched, GPU generation can still fill the whole square and leave visible square edges.

CORRECT:
Use chunk culling only as a coarse dispatch optimization, then apply camera-radius reject/fade per generated candidate in the procedural grass compute shader.

RULE:
Procedural grass must enforce radial visual falloff at candidate generation time. Do not rely on chunk selection alone for circular foliage fade.

---

### Rendering/ProceduralGrass - Legacy GPU Grass Scale Must Not Become Random By Accident

WRONG:
Treating existing type-level `Min Scale` / `Max Scale` as an automatic random range for GPU procedural grass LODs. Older GPU grass effectively used a fixed max scale, so enabling random scale from legacy values can create isolated oversized cards.

CORRECT:
Only randomize procedural grass scale when an authored LOD scale range is present. Legacy or unspecified LOD scale should resolve to a fixed value matching the previous max-scale behavior.

RULE:
Procedural grass LOD scale migration must preserve legacy fixed-size GPU output unless the scene explicitly authors a scale range.

---

### Rendering/ProceduralGrass - LOD Selection Must Use Candidate Distance For Visible Grass

WRONG:
Selecting one procedural grass LOD for an entire render chunk based on chunk distance. Large chunks can contain near and far blades, so chunk-level LOD creates visible square LOD bands.

CORRECT:
Use chunk selection only to choose active dispatch regions. Each LOD render batch must filter generated candidates by the candidate's own camera distance.

RULE:
Visible procedural grass LOD transitions must be candidate-distance based, not chunk-center based.

---

### Rendering/ProceduralGrass - Base Density Above 1 Must Increase Candidate Sampling, Not Just Saturate Acceptance

WRONG:
Treating procedural base density exclusively as a probability term (`clamp(finalDensity, 0, 1)`), so values above `1.0` only saturate acceptance and stop increasing spawned grass density.

CORRECT:
Split procedural density behavior into two parts: use base density above `1.0` to increase candidate sampling resolution (`candidatesPerAxis`), while acceptance probability uses only the `[0, 1]` base-density range.

RULE:
For procedural grass, over-1 base density must scale spatial candidate sampling. Do not rely on clamped probability alone for high-density authoring.

---

### Rendering/ProceduralGrass - Keep Candidate Distribution Axis-Aligned To Avoid Moire Artifacts

WRONG:
Applying per-cell random rotation to candidate placement coordinates before clamping to cell bounds. Rotated local lattices can interfere into large curved/moire patterns that look like circular bands from top-down views.

CORRECT:
Keep candidate placement axis-aligned in cell space (base grid + jitter + random offset), and reserve random yaw for instance orientation only.

RULE:
Procedural grass position randomization should not rotate the local candidate lattice per cell; use yaw randomization for blade orientation and offset/jitter for spatial variation.

---

### Rendering/ProceduralGrass - Terrain Height Sampling Must Be Interpolated

WRONG:
Sampling terrain height/normal from rounded texel coordinates (or relying on nearest-like sampling state) in procedural grass generation. This introduces quantized contour bands and repeating placement artifacts on sloped terrain.

CORRECT:
Use the exact terrain-mesh triangle interpolation rule (`v0,v2,v1` and `v1,v2,v3` split) for grass placement height and derive normals from the selected triangle plane in both GPU and CPU fallback paths.

RULE:
Procedural grass terrain queries must match rendered terrain geometry exactly; do not use rounded texel taps or bilinear approximations that diverge from mesh triangle topology.

---

### Rendering/ProceduralGrass - Terrain Height Texture Precision Must Preserve Signed Height Fidelity

WRONG:
Uploading procedural grass terrain height maps as replicated 8-bit RGBA grayscale, then decoding in compute. Quantization from 8-bit encoding introduces visible contour-like placement bands and local below-surface artifacts on sloped terrain.

CORRECT:
Use a single-channel signed normalized 16-bit height texture (`VK_FORMAT_R16_SNORM`) for procedural grass terrain height sampling, and decode sampled values directly as signed normalized height before scaling by terrain max height.

RULE:
Procedural grass GPU terrain height textures must use at least signed 16-bit normalized precision; do not regress to 8-bit replicated encoding for terrain height placement decisions.

---

### Rendering/Materials - Missing Albedo Must Not Sample Slot 0

WRONG:
Treating `MaterialComponent.textureIndex` default `0` as a valid albedo fallback when `albedoTextureAssetId` is unset. This silently samples bindless slot `0`, making alpha/masked behavior and perceived two-sided/backface rendering depend on texture assignment.

CORRECT:
Represent "no albedo texture" explicitly with `kInvalidIndex`, and in shaders treat invalid albedo as a neutral sample (`vec4(1.0)`) so base-color-only materials keep stable alpha/cull behavior. For masked paths without albedo, evaluate cutoff from authored/base alpha instead of arbitrary texture slot data.

RULE:
Albedo texture presence is an explicit material state. Never infer it from default numeric texture slots, and never let missing albedo fall through to bindless slot `0`.

---
### Editor/Foliage - LOD Authoring Order Must Stay Stable During Numeric Edits

WRONG:
Sorting `FoliageType::lodLevels` in-place during normalization while the inspector is actively editing `Start Distance`. Per-keystroke resorting reindexes rows, steals ImGui active-item focus, and interrupts number entry.

CORRECT:
Keep authored LOD storage order stable during editor interaction. LOD runtime selection should resolve from values (e.g., highest eligible `startDistance`) without mutating vector order during UI edits.

RULE:
Do not reorder procedural grass LOD arrays from normalization paths that run during inspector edits.

---

### Rendering/ProceduralGrass - LOD Overrides Must Not Drop Base Coverage

WRONG:
Treating LOD mesh overrides as an all-or-nothing switch and returning no mesh for any selected LOD that has no explicit override. Combined with authored `startDistance` gaps, this can make procedural grass disappear at valid camera ranges.

CORRECT:
Resolve mesh from the selected LOD override first, then fall back to the foliage type base mesh when that LOD has no override. LOD selection must also return the nearest enabled LOD when no threshold is below distance so close-range chunks still resolve to a valid LOD.

RULE:
Procedural grass LOD overrides are additive per-LOD customization, not a global disable of base mesh fallback. Missing LOD overrides must inherit base mesh coverage, and LOD selection must always resolve an enabled LOD when one exists.

---

### Rendering/ProceduralGrass - Debug LOD Flattening Must Not Leak Into GPU Dispatch

WRONG:
Switching GPU procedural grass generation topology per LOD (candidate axis, per-chunk cap, jitter perturbation strength) at chunk boundaries. Even with correct distance-based LOD selection, this creates visible chunk seams, popping, and far-field flicker as neighboring chunks resolve different LODs.

CORRECT:
Use chunk LOD for render asset grouping/selection, but keep core generation topology stable across LOD boundaries unless hysteresis/blending is implemented. In immediate mode, keep generation inputs invariant across LODs (candidate axis and generation multipliers) to avoid seam instability.

RULE:
Procedural grass chunk LOD and procedural generation topology are separate contracts; do not change spatial generation topology per chunk LOD without a transition model.

---

### Rendering/Bindless - Owned RT Slot Refresh Must Preserve Last Valid Binding During Write Layouts

WRONG:
Overwriting renderer-owned render-target bindless slots with `testTexture.view` inside `RefreshOwnedBindlessTextureSlotsForCurrentLayouts()` whenever tracked layout is not `VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL`. During normal pass sequencing this includes transient `COLOR_ATTACHMENT_OPTIMAL`/`DEPTH_ATTACHMENT_OPTIMAL` phases and can flash full-screen fallback textures.

CORRECT:
If a renderer-owned texture slot is already valid, keep its previous real binding while the tracked image layout is temporarily non-readable. Only write checkerboard fallback when a slot is actually uninitialized (`kInvalidIndex`), and refresh to the real view/sampler once the layout returns to `VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL`.

RULE:
Owned bindless render-target refresh must be monotonic across pass layout transitions: never replace a valid slot with debug fallback solely because the texture is in a transient write layout.

---

### Editor/Foliage - Render-Type UI And Mesh Paint Density Contract

WRONG:
Showing mesh-scatter controls and procedural-grass controls in the same authored foliage section, while leaving mesh `Density` disconnected from brush attempt generation. This makes `Min Spacing` feel like the only density control and forces users to reason about conflicting parameter sets.

CORRECT:
Render-type authoring UI must be split by behavior: mesh foliage exposes authored scatter/paint controls, procedural grass exposes grid/mask/GPU generation controls, and mesh paint attempt count must scale with authored `Paint Density` independently from `Min Spacing`.

RULE:
Foliage editor UI and paint semantics must follow the render-type contract. Mesh foliage `Density` is attempt frequency, `Min Spacing` is an acceptance filter, and procedural grass controls must stay isolated from mesh-scatter authoring.

---

### Rendering/ProceduralGrass - GPU Batch Liveness Must Not Depend On CPU Instance Payload

WRONG:
Filtering procedural grass batches with CPU-instance guards such as `batch.instances.empty()` or `batch->instanceCount == 0u` during submission-list build, per-frame reservation, or draw loops. GPU procedural paths can have stale/placeholder CPU counts while compute-owned indirect draws are still valid, which drops one frame of grass submission.

CORRECT:
Use procedural-aware liveness checks: GPU procedural batches stay live when dispatch payload is valid (`dispatchChunks` non-empty and positive generation budget), and are skipped only when payload is truly empty or required GPU resources are missing.

RULE:
For GPU procedural grass, batch liveness must be derived from GPU dispatch/resource contracts, never from CPU instance-vector emptiness or CPU instanceCount.

---

### Rendering/ProceduralGrass - Compute-To-Indirect Safety And Stable Wind Seed Contract

WRONG:
Letting procedural grass compute reuse stale indirect-buffer state, omitting host-write visibility for indirect resets, or deriving grass wind variation from draw-order-dependent `gl_InstanceIndex` seeds. Under dense grass this can corrupt indirect draws, overflow instance buffers into visual corruption, and make wind tremble whenever batch ordering changes.

CORRECT:
Reset the procedural grass counter and indirect `instanceCount` every frame while preserving the static indirect draw fields, barrier host-written indirect/counter state before compute, clamp/generated writes against explicit capacities, and derive grass wind variation from stable instance/world data instead of submission order.

RULE:
GPU procedural grass must treat compute output, counter state, and indirect draw commands as one explicit contract: bounded writes, deterministic reset order, valid compute->draw barriers, and stable per-instance wind seeds that do not depend on batch ordering.

---

### Rendering/ProceduralGrass - Chunk Budgets Must Own Indirect FirstInstance Ranges

WRONG:
Moving procedural grass to chunked GPU generation while still treating the output as one global append-only instance stream. If chunks reserve space without owning matching indirect `firstInstance` ranges and per-chunk counters, accepted instances can overwrite unrelated chunks or leave indirect draws reading undefined gaps.

CORRECT:
Chunked procedural grass must reserve explicit per-chunk instance ranges on CPU, reset one indirect command per chunk with the matching `firstInstance`, and let compute write only within that chunk-local budget while updating that command's `instanceCount`.

RULE:
Any chunked GPU grass path must couple three things together: CPU-reserved chunk ranges, chunk-local atomic budgets, and indirect commands that point at those exact ranges. Never reintroduce a single unbounded global append contract once chunk dispatch owns LOD/culling.

---

### Rendering/HISM - Stride Variants Must Preserve Instance-Buffer Vertex Inputs

WRONG:
Resolving a foliage/grass HISM batch to the dedicated instance-buffer pipeline, then replacing that pipeline with a normal non-instanced stride variant when the mesh vertex stride is non-default. The normal stride shader reads transforms from the SSBO, where HISM only writes one batch record, so all instances can collapse to the batch identity/origin transform.

CORRECT:
For HISM/grass batches with non-default mesh vertex strides, create stride variants of the instance-buffer pipelines themselves. Those variants must keep binding 1 as `VK_VERTEX_INPUT_RATE_INSTANCE` for the four model-matrix columns while only changing binding 0's mesh vertex stride.

RULE:
Any renderer pipeline used for HISM instance-buffer draws must preserve the per-instance model-matrix vertex input contract. Never substitute a regular SSBO-transform stride pipeline for an instance-buffer HISM batch.

---

### Editor/Foliage - Undo Commands Must Not Reapply Live Paint By Raw Vector Mutation

WRONG:
Recording a foliage paint stroke after instances were already added to the live terrain, then calling `UndoRedoSystem::Execute(...)` on a command whose `Execute()` blindly `push_back`s the same instances into `foliage.instances`. This duplicates instances and bypasses FoliageWorld cell, ID, dirty, and cache bookkeeping.

CORRECT:
Foliage command replay must be idempotent for already-applied strokes and must route additions through `Scene::AddFoliageInstance(...)`. Raw vector mutation is only safe inside scene-owned rebuild/import code that also rebuilds all derived indices and cells.

RULE:
Editor undo/redo for foliage must use FoliageWorld mutation APIs or an idempotent replay path. Do not mutate `terrain.foliage.instances` directly from editor commands.

---

### Editor/Runtime/Foliage - HISM Render Groups Must Share The Same World-Instance Contract

WRONG:
Updating the runtime HISM path to use `HISMRenderGroupCache::sharedInstances` as the world-space instance buffer while leaving the editor path on per-group `HISMRenderGroup::instances`. This lets editor rendering drift from the runtime transform/cache contract and can make newly painted foliage appear stacked at the origin or reuse stale instance buffers.

CORRECT:
Both runtime and editor HISM aggregation must rebuild `sharedInstances` from `terrainWorld * localInstance` when visibility, foliage content, or terrain transform changes. Per-submesh groups should reference that shared span and use the cache `instanceContentRevision` for upload revision identity.

RULE:
`HISMRenderGroupCache::sharedInstances` is the authoritative renderer-facing foliage instance buffer in both runtime and editor paths. Do not reintroduce per-group transform ownership unless every path is updated together.

---

### Scene/FoliagePaint - Terrain-Owned Foliage Instance Position Must Be Stored In Terrain Local Space

WRONG:
Passing world-space foliage hit positions directly into `FoliageInstance.position` for terrain-owned foliage. Cell keys, erase radius checks, and render-time `terrainWorld * localModel` composition then operate on mixed spaces and can collapse painted foliage toward terrain origin.

CORRECT:
Convert every foliage hit position to the foliage owner's local space inside `ApplyFoliageBrush(...)` before storage (terrain and static-mesh hit surfaces alike), validate local X/Z bounds before add, and keep render composition as `terrainWorldMatrix * TRS(instance.position, ...)`.

RULE:
`FoliageInstance.position` is terrain-owner local space only. Never store world-space positions in terrain-owned foliage instances.

---

### Runtime/Editor/Renderer - Terrain-Owned Foliage Instance Caches Must Encode Terrain Transform Or Ownership

WRONG:
Caching terrain foliage HISM world-instance buffers or procedural grass renderer batches without any terrain transform/ownership signal. After foliage stopped using the terrain draw path, cached instance data could be reused with origin-baked transforms or aliased across terrain-owned grass submissions, collapsing foliage back to the terrain origin.

CORRECT:
When terrain-local foliage data is converted to world-space for renderer submission, the cache that owns those world transforms must invalidate on terrain transform changes, and renderer batch keys for procedural grass must encode terrain ownership before reusing instance buffers.

RULE:
Any cache or renderer batch that owns terrain-derived world-space foliage instances must include a terrain transform or terrain identity signal in its invalidation/key contract. Terrain-local generation and terrain render-pipeline classification are separate concerns.

---

### Scene/ProceduralGrass - Tile Update Must Not Hash Full Terrain Payload Every Frame

WRONG:
Computing full-buffer hashes of `terrain.heightData` and all terrain weightmap payloads every frame inside `UpdateProceduralGrassTiles` to detect edits. On large terrains this alone can consume multi-millisecond CPU time even when the scene is steady.

CORRECT:
Gate procedural grass terrain/paint invalidation using lightweight dirty-signal hashes derived from existing chunk and weightmap dirty metadata, and update tile dirtiness/revisions from those signals.

RULE:
Per-frame procedural grass update paths must never scan/hash full terrain height or paint buffers in steady state; change detection must be metadata-driven.

---

### SceneSerializer/Foliage - New FoliageRenderType Values Must Be Added to the TFT Deserializer Switch

WRONG:
Adding `ProceduralGrass` (2) to the `FoliageRenderType` enum but not adding it to the TFT block deserializer switch statement. Scenes saved with `renderType=2` fail to load with `SceneSerializerError::InvalidFormat` because the switch only accepts `Mesh` (0) and `Grass` (1).

CORRECT:
When adding a new `FoliageRenderType` value, add it to the TFT deserializer switch AND update the `castShadows` default condition if needed. Also initialize any runtime data (like density maps) that the new type depends on in the post-processing section.

RULE:
Every `FoliageRenderType` value must have a corresponding case in the TFT serialization switch. Adding an enum value without updating the deserializer will silently corrupt scene load for any saved scene containing the new type.

---

### SceneSerializer/Foliage - Density Maps Must Be Initialized After Load for Procedural Grass

WRONG:
Loading a procedural grass type from a scene file leaves `proceduralDensityMaps` empty because density maps are not serialized. `UpdateProceduralGrassTiles` skips tile generation when the density map is empty, resulting in no grass appearing after scene load.

CORRECT:
In the post-processing section after loading all foliage types, initialize density maps to full density (all 1.0f) for any `ProceduralGrass` type that doesn't have an existing density map. This ensures grass appears everywhere on load, matching the "paint to erase" workflow.

RULE:
Runtime-generated data that is required for a feature to function must be initialized after deserialization, either by serializing it or by generating sensible defaults.

---

### Runtime/ProceduralGrass - Renderer Batch Keys Must Be Unique Per Tile

WRONG:
Submitting every visible procedural-grass tile through the renderer with the same state-only grass batch key. The renderer cache reuses one batch slot, so later tiles overwrite earlier ones and only the last compatible tile survives with correct instance data.

CORRECT:
Procedural grass must submit a stable per-tile batch key plus a stable tile upload revision. Shared mesh/material/shader state can still be sorted together, but renderer cache ownership stays tile-local so clean tiles keep their own instance buffers.

RULE:
Any renderer cache key that owns per-tile instance data must encode tile identity, not just render state. State grouping and cache identity are separate concerns.

---

### Runtime/ProceduralGrass - Procedural Submission Must Preserve Mesh Submesh And Material-Slot Layout

WRONG:
Submitting a procedural grass mesh as one whole-mesh draw using `indexCount = meshView.indexCount`, `firstIndex = 0`, and only `materialSlots[0]`. Meshes that rely on submesh index ranges or imported material-slot mapping render with the wrong section layout and can appear distorted or unlike the authored asset.

CORRECT:
Procedural grass submission must mirror the normal foliage mesh contract: iterate submeshes when metadata exists, use each submesh's `indexOffset` / `indexCount`, honor imported `materialIndex`, resolve the effective material per submesh, and submit one instanced grass batch per tile × submesh.

RULE:
Any rendering path that consumes imported mesh geometry must preserve the mesh's submesh/material-slot contract. Whole-mesh fallback is only valid when the asset has no submesh metadata.

---

### Runtime/ProceduralGrass - Visible Tiles Must Merge Into Stable Render Groups

WRONG:
Submitting one procedural-grass draw batch per visible tile. Even though each draw is instanced, draw count and instance-buffer churn still scale with tile count, so batching collapses as painted grass area grows.

CORRECT:
Merge visible procedural-grass tiles into cached render groups keyed by compatible authored grass state, rebuild those groups only when visible-tile membership/content or render state changes, and submit renderer grass draws from the merged groups instead of directly from tiles.

RULE:
Procedural grass batching is measured at the render-group level, not the tile level. Tiles are a generation/culling unit; render groups are the submission unit.

---

### SceneSerializer/ProceduralGrass - Authored Density Masks And Tuning Must Be Serialized

WRONG:
Keeping procedural grass density maps and tile-generation settings as runtime-only state. Grass appears while the editor session is alive, but save/load drops the painted mask or reverts generation settings.

CORRECT:
Serialize procedural grass tuning (seed, tile size, cull distance, patch settings, layer masks, density map resolution) and the authored density mask itself. Legacy scenes without density-map records may still need a compatibility default.

RULE:
If a terrain authoring workflow changes visual output through painted procedural data, that authored data must round-trip through scene serialization.

---
WRONG:
Calling `TryResolveSubmissionMaterial`, `BuildSubmissionMaterialKey`, and `BuildHismRenderStateHash` inside the per-type loop on every frame. For scenes with many foliage types this costs several ms of CPU time per frame even when nothing has changed.

CORRECT:
Store a `HISMTypeResolvedState` per terrain×typeIndex key in `MainLoop`. Gate the full resolve behind an asset-key staleness check (mesh/material/shader/castShadows IDs + subMeshCount). On steady frames the resolved state is consumed directly without any mesh or material API call.

RULE:
Anything that resolves asset IDs to live objects (material components, pipeline keys, submesh data) must be cached behind staleness detection. Per-frame unconditional resolution is always a bug in a steady-state scene.

---

### Runtime/Foliage - Instance Transforms Must Not Be Duplicated Per Submesh

WRONG:
Building a `std::vector<Mat4x4> group.instances` copy inside each `HISMRenderGroup` when a mesh has multiple submeshes. For N submeshes this multiplies instance memory and copy time by N.

CORRECT:
Keep one `sharedInstances` buffer in `HISMRenderGroupCache`. All groups for a given type reference `Span<const Mat4x4>(groupCache.sharedInstances.data(), groupCache.sharedInstances.size())`. The `instanceContentRevision` advances only when the leaf set or foliage revision changes, not on render-state (material/shader) changes.

RULE:
Upload revision and instance buffers are tied to instance content, never to render state. Render-state-only changes must be zero-copy for instance data.

---

### Runtime/Foliage - Frustum Hash Must Be Quantized to Avoid FP-Noise Cache Misses

WRONG:
Using `PackFloatBits` (exact IEEE-754 representation) in `BuildHismFrustumHash`. Sub-ULP noise in the VP matrix causes the frustum hash to change every frame even when the camera is stationary, triggering full visibility-cache rebuilds every frame.

CORRECT:
Quantise each plane normal to 1/512 resolution (≈0.11°) and distance to 1/16 world units using `static_cast<i64>(value * kQ)` before hashing. This tolerates FP noise while still being precise enough to detect real camera movement. Apply the same quantization in both `MainLoop.cpp` and `EditorApp.cpp`.

RULE:
Any hash used to gate a CPU cache must be insensitive to floating-point noise. Use quantized integer representations, not raw float-bit patterns, for frustum and transform hashes.

---

### Runtime/Foliage - Sort Submission List Only When Order Could Have Changed

WRONG:
Calling `std::stable_sort` on `m_visibleFoliageSubmissions` unconditionally every frame. On steady scenes with many HISM types this can cost 0.5–1 ms per frame for no benefit.

CORRECT:
Set `m_foliageSubmissionsNeedSort = false` at the start of each frame (when submissions are cleared). Set it `true` inside `rebuildRenderGroups` when any type rebuilds its groups. Gate the `stable_sort` in `PrepareVisibleFoliageSubmissions` behind this flag.

RULE:
Sorting a stable list is wasted work. Gate any sort behind a dirty flag that is only set when the elements or their relative order could have changed.

---

### Scene/Foliage - Recursive Tree Build Must Not Hold Vector References

WRONG:
Holding a `std::vector` element reference across recursive calls that can `push_back` into the same vector. In the HISM tree builder, this let child recursion reallocate `tree.nodes` while the parent still held `tree.nodes.back()`, which crashed inside iterator orphaning during foliage tool rebuilds.

CORRECT:
Store the node index, recurse first, and then re-fetch the node by index before writing parent fields. If a recursive builder grows the same vector it is indexing, never keep a live element reference across the recursive call boundary.

RULE:
Recursive builders that append to their own storage must use stable indices, not long-lived references into the same vector.

---

### Rendering/Vulkan - In-Frame Idle Wait Contract

WRONG:
Calling `vkQueueWaitIdle` or `vkDeviceWaitIdle` from frame-hot runtime/editor paths (for example, mesh invalidation during active rendering), which serializes CPU/GPU and creates multi-millisecond `EndFrame`/frame pacing stalls.

CORRECT:
Route destruction through per-frame retire queues/fence-safe deferred release and only allow explicit idle waits in setup/shutdown/recreate paths. Instrument all idle waits with active-frame warnings so accidental hot-path waits are visible immediately.

RULE:
No queue/device idle waits are allowed during normal frame rendering flow. Frame-hot asset invalidation and resource turnover must use deferred retire semantics.

---

### Rendering/Runtime/Editor - Grass Queue Ownership Contract

WRONG:
Submitting grass through the generic scene mesh queue and then relying on generic bindless flush (`DrawSubmittedBindlessMeshes`) for grass-heavy foliage scenes. This amplifies generic queue pressure, inflates generic sort cost, and drags editor selection/picking/outline/shadow routing through grass payloads.

CORRECT:
Route grass through a dedicated renderer grass queue (`SubmitBindlessGrassDraw`) and dedicated prep seam (`DrawSubmittedGrassBatches`), keep generic mesh stats focused on non-grass submissions, and keep grass out of selection/picking/outline paths by default.

RULE:
Grass submissions must never re-enter the generic mesh queue unless explicitly needed for a non-default debug path. Foliage and grass queue ownership must remain explicit and separately profiled.

---

### Rendering/Runtime/Editor - Grass Resolved-State And One-Time Sort Contract

WRONG:
Resolving grass pipeline/mesh/descriptor state from caches during every grass draw in shadow/main/gbuffer loops and re-sorting grass batches every frame, which keeps `GrassMaterialLookup`/submission CPU time elevated even after cell-level batching.

CORRECT:
Pre-resolve and cache Vulkan handles on each grass render batch, rebuild/sort the submitted grass batch list only when batch membership or render-state revision changes, and use last-bound state tracking to skip redundant pipeline/descriptor/buffer binds in draw loops.

RULE:
Grass hot-path draw code must consume a resolved batch cache (not unordered-map lookups) and may only re-sort when the grass batch cache changes.

---

### Rendering/Runtime/Editor - Grass Must Batch Before Renderer Submit

WRONG:
Submitting grass to the renderer as one `BindlessMeshDrawDesc` per visible instance or per small cell, even when grass has a nominally separate queue name. This still explodes submission count, trips queue caps like `Grass draw queue full (4096 draws/frame)`, and makes `DrawSubmittedBindlessMeshes()` or equivalent renderer prep work scale with dense grass placement.

CORRECT:
Collapse adjacent grass submissions that share mesh/material/shader/submesh state into one renderer-owned grass batch with many instance transforms, and draw that batch directly in dedicated grass shadow/main/gbuffer paths with `instanceCount > 1`.

RULE:
Dense grass must be submitted as batched instanced draws. Grass may not be represented internally as one generic mesh draw item per instance, and dedicated grass rendering must bypass `sceneDrawQueue` / generic bindless sort-and-append flow.

---

### Scene/Runtime/Editor - Grass Frustum Culling Must Run Every Frame

WRONG:
Caching the post-frustum visible cell set keyed only by camera cell position and cull distance. When the camera rotates within the same cell, the stale visible set (including cells now behind the camera) is reused. The frustum test only ran inside the "visibility dirty" else branch, so rotating without moving never re-tests the frustum. Both runtime and editor had this bug — editor had an explicit `!canReuseGrassVisibility` guard that prevented frustum tests on reuse frames.

CORRECT:
Separate the visibility cache into two layers:
1. `candidateCells` — distance-culled only; keyed by `(cameraCell, cullDistance)`.
2. Frustum tests run **every frame** on the candidate set.
For the runtime: hash the post-frustum visible cell set with FNV-1a; dirty the submission cache only when the hash changes.
For the editor: compute a quantised frustum-orientation hash (6 × plane normals × 512); include it in `canReuseGrassSubmissions` so submission rebuilds when the frustum rotates.

RULE:
`GrassVisibilityCache.candidateCells` is distance-culled only. Frustum tests must never be guarded by a "same camera cell" shortcut. The submission cache may reuse draws only when both the candidate set AND the frustum orientation are unchanged.

---



WRONG:
Rebuilding grass-visible cell lists and grass submission payloads every frame (or coupling reuse to total-cell scans), so grass CPU time grows with total painted foliage and camera-stationary frames still do full submission work.

CORRECT:
Use camera-cell range candidate generation, cache visible cell keys by `(cameraCell, cullDistance, dirty-state)`, and rebuild grass submission groups/draw payloads only when visible cells or visible-batch data actually change.

RULE:
Grass culling/submission frame loops must be cache-first: no frame-global cell scans, no per-cell submission rebuilding, and no grass instance traversal on unchanged camera-cell frames.

---

### Scene/Runtime/Editor - Grass Submission Near-Camera Cell Query Contract

WRONG:
Scanning every foliage cell each frame in submission/culling seams, so grass CPU cost scales with total painted cells even when most cells are far outside the camera neighborhood.

CORRECT:
Build foliage candidate cell keys from camera-local ranges (cell size + authored cull distance), then cull/submit only candidate cells; grow scratch vectors by capacity doubling and reuse them across frames.

RULE:
Grass submission cost must scale with visible/near-camera cells, not total world grass count. Per-frame foliage loops must not globally iterate all cells unless cull range is explicitly unlimited.

---

### Scene/Runtime - FoliageWorld v2 Dedicated Path Contract

WRONG:
Routing foliage through the generic scene mesh submission queue and mutating foliage instances/cells from ad hoc paint code paths.

CORRECT:
Use the dedicated FoliageWorld seams (AddFoliageInstance, RemoveFoliageInstancesInRadius, cluster dirty tracking, visible-cluster rebuild/upload), and flush foliage through a dedicated runtime submission path (RenderVisibleFoliage) with foliage-specific Tracy zones.

RULE:
Foliage instances must be managed and submitted as FoliageWorld data, never as regular entity-mesh workflow. Only affected clusters may be dirtied/rebuilt/uploaded.

---

### Scene/Runtime/Editor - Foliage Submission Cache Invalidation Contract

WRONG:
Mutating authored terrain foliage data in the editor and only marking the foliage component dirty, while leaving the grass visibility/submission caches reusable for the next viewport frame. That allows the editor to keep drawing stale mesh/material batch payloads after foliage type edits.

CORRECT:
When foliage authoring changes any render-affecting type data, invalidate the grass visibility cache and the grass submission cache immediately so the next frame rebuilds the visible draw payload from the updated foliage state.

RULE:
Editor foliage edits must invalidate cached grass visibility and submission state at the mutation boundary; do not rely on a later rebuild pass to make stale draws disappear.

---
### Scene/Runtime/Editor - Terrain Shared Index + Descriptor Update Contract

WRONG:
Submitting terrain chunks with per-chunk duplicate index payloads and recomputing terrain descriptor/splat draw metadata per chunk each frame.

CORRECT:
Keep terrain chunk vertices per chunk, but resolve shared terrain index handles per (chunkResolution, LOD, skirts) and route chunk draws through shared index buffer keys. Prepare terrain splat/descriptor payload once per terrain per frame and reuse it across chunk draws.

RULE:
Terrain LOD topology resources are shared assets and must not be recreated per chunk or per frame. Terrain descriptor/weightmap updates should only occur when terrain material/splat resources actually change; emit warnings when updates happen every frame.

---
### Scene/Runtime/Editor - Terrain Chunk Submission Pressure Contract

WRONG:
Keeping small default terrain chunk sizes and permissive far-distance terrain submission so frame cost scales mostly with chunk count rather than per-chunk shader/material cost.

CORRECT:
Use performance-oriented terrain defaults (larger chunks, aggressive LOD thresholds, max render distance) and enforce chunk culling in both runtime and editor submission loops before draw submission.

RULE:
Terrain performance tuning must prioritize reducing submitted chunk count first. Terrain submission seams must track and surface total/visible/submitted/culled chunks and LOD distribution, and must never rebuild chunk meshes for LOD-only changes.

---


### Rendering/Scene - Terrain GPU Debug Ownership Contract

WRONG:
Adding terrain GPU profiling toggles only in renderer internals without driving them from scene-level settings, while leaving terrain submission paths (runtime/editor) unaware of forced LOD, chunk caps, or terrain-only shadow/material overrides.

CORRECT:
Keep terrain GPU debug controls in `RenderSettingsComponent` and apply them at the ECS-to-render submission seams in both runtime and editor (LOD override, submission cap, shadow suppression, blend suppression, flat material override). Pair the controls with explicit GPU timestamp zones for terrain shadow/main/material/overlay passes.

RULE:
Terrain performance debug behavior must be scene-config driven and submission-owned, with mirrored runtime/editor behavior and renderer GPU timing markers named consistently for panel/profiler consumption.

---


### Scene/Serialization - Terrain Foliage Persistence Contract

WRONG:
Serializing terrain entities without persisting `TerrainFoliageComponent` content (foliage types, grass parameters, instances, and stable instance IDs), which makes foliage disappear after scene reload.

CORRECT:
Scene save/load must serialize and restore the full terrain foliage payload, including foliage type settings, grass parameter arrays, instances, and instance ID continuity. Instance source-surface references must be stored via serialized entity indices and remapped after entity creation on load.

RULE:
Any terrain-authoring scene format change must treat foliage as first-class persisted terrain data; never ship terrain serialization that omits foliage payloads or leaves source-surface references unresolved.

---


### Scene/Editor/Runtime - Foliage Material Slot Parity Contract

WRONG:
Treating foliage type material assignment as a single asset while rendering multi-submesh foliage meshes, causing every submesh to resolve the same material and exposing only one material control in the foliage panel.

CORRECT:
Store foliage materials as per-slot arrays, render one foliage material picker per resolved mesh slot, serialize slot arrays, and resolve per-submesh slot material in both editor and runtime foliage draw paths.

RULE:
Foliage material authoring and rendering must stay slot-aware end-to-end. Any foliage mesh with multiple material slots must never collapse back to single-material assignment in UI, serialization, or draw submission.

---


### Editor/Runtime - Foliage Effective Material Resolution Parity Contract

WRONG:
Applying foliage materials in editor-only draw paths from explicit slot assets only, while runtime uses full effective-material fallback resolution (`slot override -> imported slot material -> mesh/entity fallback`). This creates editor-only white/untextured foliage regressions.

CORRECT:
Resolve foliage draw materials in editor and runtime through the same effective-material path for each submesh slot.

RULE:
Any foliage material resolution change must keep editor and runtime fallback order identical per submesh slot.

---


### Scene/Runtime - Foliage Default Application Contract

WRONG:
Re-applying foliage "defaults" during runtime rebuild (`RebuildFoliageBatches`) and force-writing grass cull distances every dirty update. This silently stomps authored foliage settings and can make all grass disappear when camera distance exceeds the forced cull range.

CORRECT:
Apply foliage defaults only at explicit authoring seams (new foliage type creation or render-type switch), and keep rebuild paths normalization-only.

RULE:
Runtime/editor rebuild/update loops must never mutate authored foliage tuning values (especially cull distances). Defaults are one-time authoring helpers, not per-frame/per-rebuild behavior.

---


### Scene/Terrain - Chunked LOD Mesh Ownership Contract

WRONG:
Treating terrain chunk runtime mesh ownership as a single `chunk.mesh` handle, or rebuilding only one LOD mesh while switching chunk LODs at runtime.

CORRECT:
Each terrain chunk owns a fixed set of prebuilt LOD meshes. Dirty rebuild must regenerate every LOD mesh, include the final chunk border sample at each LOD step, and optionally emit skirts from duplicated border vertices. Runtime LOD switches only choose which prebuilt mesh handle to submit.

RULE:
Terrain LOD selection and terrain mesh rebuild are separate concerns: LOD transitions must not trigger mesh generation, and a chunk is only considered rebuild-complete when all required LOD mesh handles are valid.

---


### Rendering/Bindless - DrawParameters SSBO Fragment Stage Access Contract

WRONG:
Declaring the DrawParameters SSBO (set 1, binding 7) with only `VK_SHADER_STAGE_VERTEX_BIT` while multiple fragment shaders (`LightingPass.frag`, `Terrain.frag`, `GBuffer.frag`, `Bindless.frag`) directly index `drawParams[fragDrawIndex]` in the fragment stage. This causes Vulkan validation errors and undefined fragment behavior that silently breaks terrain splat sampling, material lookups, and selection metadata.

CORRECT:
Binding 7 in `VulkanBindless::CreateLayouts()` must use `VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT` because draw parameters are read both in vertex (for draw index resolution) and fragment (for terrain blending, material type, selection ID).

RULE:
Whenever any fragment shader includes `GpuDrawParameters.glslinc` and accesses `drawParams[]`, binding 7 in the descriptor set layout MUST include `VK_SHADER_STAGE_FRAGMENT_BIT`. Audit stage flags any time a new fragment shader is added that reads per-draw SSBOs.

These rules override all others. Violating them WILL cause regressions.

---


### Editor/Scene - Foliage Mesh Owner Activation Contract

WRONG:
Auto-creating a `TerrainComponent` for selected mesh foliage owners inside per-frame preview/hover seams, then filtering static-mesh foliage hits by `has TerrainComponent`, which can trigger editor instability and make mesh owners unpaintable.

CORRECT:
Keep per-frame preview/hover seams read-only for foliage owner resolution, gate mesh-owner `TerrainComponent` creation behind explicit user action, and classify static-mesh foliage surfaces by mesh geometry (`!= TerrainPatch`) rather than component presence.

RULE:
Foliage owner provisioning must never mutate ECS from passive selection/hover flow. Static-mesh foliage eligibility must not be invalidated by attaching foliage storage components.

---


### Rendering/Terrain Paint - Active Bindless Shader Parity Contract

WRONG:
Implementing Terrain Paint v1 splat blending only in one fragment path (`GBuffer.frag.glsl`) while the active bindless scene fragment shader still resolves a single material sample.

CORRECT:
Keep terrain splat/layer blending logic and draw-parameter usage in parity across every active bindless terrain fragment path, including the shader actually loaded by the bindless pipeline.

RULE:
When terrain draw metadata ABI or blend logic changes, verify all active bindless terrain fragment shaders consume `GpuDrawParameters` terrain fields consistently before shipping.

---


### Rendering/Terrain Paint - Dedicated Terrain Pipeline Routing Contract

WRONG:
Submitting terrain chunk meshes through generic bindless mesh draw routing, which can silently bind non-terrain fragment paths and hide valid splat/paint metadata even when CPU weightmaps and previews are correct.

CORRECT:
Use an explicit terrain draw submission path and route terrain-tagged draws to dedicated terrain shaders/pipeline, while preserving shared `GpuDrawParameters` terrain metadata packing.

RULE:
Terrain paint visibility debugging must verify both metadata values and pipeline routing. Terrain submissions must not rely on generic bindless pipeline selection.

---


### Rendering/Terrain Paint - Layer Base Alpha Visibility Contract

WRONG:
Forwarding imported material `baseColor.a` into terrain layer metadata and letting terrain layer visibility depend on that alpha, which can silently drop painted layers for materials authored with zero/legacy alpha.

CORRECT:
Treat terrain paint layers as opaque blend contributors and force terrain layer base alpha to `1.0` when packing draw metadata.

RULE:
Terrain paint visibility must not be gated by source material alpha channels. Terrain layer alpha in draw metadata is opaque by contract.

---


### Scene/Rendering - Terrain Weightmap Channel Ownership Contract

WRONG:
Keeping terrain paint layers as loosely inferred slot weights so brush writes, scene persistence, and shader sampling can disagree on which RGBA channel owns each layer.

CORRECT:
Store explicit per-layer `weightmapIndex/channelIndex` mappings, mutate weight pixels through those mappings, and keep renderer sampling aligned to the same fixed mapping (`layer0->R`, `layer1->G`, `layer2->B`, `layer3->A`).

RULE:
Terrain paint data flow must be explicit and identical end-to-end: layer metadata, CPU weight writes, GPU upload, and shader channel reads must reference the same weightmap/channel ownership.

---


### Rendering/Terrain Paint - Runtime Texture Slot Stability Contract

WRONG:
Calling `RegisterRuntimeTextureRgba8(...)` every time a terrain weightmap is dirty, which allocates a new runtime bindless texture slot each paint update and churns `gpuTexture` indices.

CORRECT:
Register the terrain splat runtime texture once when `gpuTexture` is invalid, then update that existing runtime texture by index on subsequent dirty uploads.

RULE:
Terrain weightmap GPU uploads must preserve `TerrainWeightmap::gpuTexture` after first successful registration; dirty updates should refresh pixel contents in place for the same runtime texture index.

---


### Scene/Editor - Terrain Ensure Path Runtime Cost Contract

WRONG:
Running full terrain-weightmap normalization inside `EnsureTerrainSplatMaps(...)` and calling it from per-frame editor/runtime draw paths, causing terrain paint mode to scan every texel repeatedly each frame.

CORRECT:
Keep `EnsureTerrainSplatMaps(...)` as a lightweight storage/mapping guard; run full weightmap normalization only on mutation/load seams.

RULE:
Terrain ensure/validation helpers used in frame loops must stay O(1) with respect to weightmap texel count.

---


### Editor/Scene - Registry Copy Terrain Persistence Contract

WRONG:
Using `EditorApp::CopyRegistryToRegistry(...)` for scene open/save/snapshot/play seams without copying `TerrainComponent`, which silently downgrades terrain entities to mesh-only `TerrainPatch` records and later saves flattened recovered height data.

CORRECT:
Always copy `TerrainComponent` through editor registry-clone seams, and when cloning terrain runtime state invalidate copied chunk mesh handles (`chunk.mesh`) while re-queuing dirty rebuild metadata (`pendingChunkRebuildCount`, `nextChunkRebuildIndex`) so each destination registry owns its own terrain rebuild lifecycle.

RULE:
Every editor registry copy seam must preserve terrain authoring data and must never share runtime terrain chunk mesh handles across registries.

---


### Scene/Terrain - Terrain Mesh Pair Persistence Contract

WRONG:
Serializing terrain state without guaranteeing a paired `MeshComponent`, which allows terrain entities to reload without terrain patch mesh metadata/material/shadow flags when the mesh payload is missing.

CORRECT:
At scene serialization seams, enforce `hasTerrain => hasMesh` and normalize terrain mesh payload from terrain data (`TerrainPatch` geometry, base material slot, and terrain shadow flags) in both save and load paths.

RULE:
Terrain scene persistence must always treat terrain and terrain mesh metadata as a paired contract. Do not serialize or restore `TerrainComponent` without a corresponding mesh payload.

---


### Scene/Terrain - Legacy Footprint Scale Ownership Contract

WRONG:
Recovering mesh-only `TerrainPatch` scenes by deriving terrain width/length from transform scale but leaving that scale unchanged, which applies terrain footprint in both generated mesh positions and entity transform and doubles terrain size after load.

CORRECT:
When recovering legacy terrain from mesh-only records, treat terrain dimensions as footprint ownership and normalize transform X/Z scale back to authored extra scale (`+/-1` for legacy data) before final component installation.

RULE:
Terrain width/length ownership must live in `TerrainComponent` mesh generation data. Legacy recovery paths must not preserve duplicated footprint encoding in transform scale.

---


### Editor/Terrain - TerrainPatch Selection Recovery Contract

WRONG:
Treating the Terrain panel as `TerrainComponent`-only UI, so selecting a `TerrainPatch` entity with missing or stale terrain authoring state falls back to creation mode even though the user selected a terrain object.

CORRECT:
Recognize selected `TerrainPatch` entities as terrain-owned editor selections, recover missing terrain authoring state from mesh/collider data when needed, and normalize legacy footprint scale before syncing presentation.

RULE:
Editor terrain tooling must key off terrain ownership, not only the presence of a preexisting terrain component. Terrain selections should recover authoring state rather than dropping to creation UI.

---


### Editor/Terrain Paint - Splat Init + Used Slot Persistence Contract

WRONG:
Blocking Paint-tab brush application before `EnsureTerrainSplatMaps(...)` can initialize the CPU splat payload, scaling paint strength down so far that live strokes appear inert, and serializing every fixed paint slot as an active layer on save.

CORRECT:
Let the Scene paint seam self-initialize splat weights before validating paintable data, keep live paint strength perceptible during drag, and persist explicit paint-slot `used` state so only real layers reload as active.

RULE:
Terrain paint interactivity must not depend on preexisting splat-weight allocation or phantom serialized slots. Paint paths should initialize missing CPU splat data on demand, and scene persistence must distinguish used vs unused fixed paint slots.

---


### Rendering/Terrain Paint - Layer Material Payload Contract

WRONG:
Passing only terrain-layer albedo texture indices to the active GBuffer terrain paint path, which makes non-base RGBA layers disappear when their materials rely on base color or when their albedo textures are not resolved yet.

CORRECT:
Pass enough per-layer material data for every fixed RGBA channel to render independently. Terrain splat blending must multiply resolved albedo textures by layer base color and fall back to base color when no texture is bound.

RULE:
Terrain Paint v1 rendering is a fixed-slot RGBA blend, not a layer-0 material fallback. Every paint channel must carry visible material color data through the draw-parameter ABI.

---


### Rendering/Terrain Paint - Draw-Parameter ABI Alignment Contract

WRONG:
Packing `GpuDrawParameters` as a 148-byte CPU struct with `terrainLayerBaseColors` starting immediately after scalar arrays, while GLSL std430 alignment moves `vec4` arrays to 16-byte boundaries and expects a 160-byte stride.

CORRECT:
Keep CPU and GLSL draw-parameter layout identical by adding explicit padding before `terrainLayerBaseColors`, asserting the exact offsets/size in C++, and mirroring the same padding field in `GpuDrawParameters.glslinc`.

RULE:
Any SSBO struct that places `vec4` arrays after scalar arrays must include explicit cross-language padding and stride assertions. Never assume contiguous scalar packing equals std430 layout.

---


### Editor/Runtime Terrain Paint - Used Slot Span Contract

WRONG:
Using contiguous active-layer count as both slot validation and renderer layer count, which drops valid sparse higher RGBA channels and invalidates selected paint slots after load/migration states.

CORRECT:
Treat paint layers as fixed RGBA slots: validate selection by `paintLayerUsed[slot]`, and advertise render layer span as `highestUsedSlot + 1` so all used channels can contribute.

RULE:
Terrain Paint v1 slot indices are channel indices. Do not replace slot-index semantics with compact active-count indexing in editor/runtime paint or render metadata paths.

---


### Editor/Terrain Paint - Brush Hit Coordinate Ownership Contract

WRONG:
Computing paint splat center only from world/local position remapping, which can drift from the terrain hit sample under legacy transform/footprint conventions and make brush strokes appear inert at the cursor.

CORRECT:
Drive terrain paint splat-center placement from terrain raycast sample coordinates (`sampleX/sampleZ`) converted directly to splat texel space.

RULE:
Terrain paint stroke placement must be sample-index driven, not position-remap driven, whenever terrain raycast sample indices are available.

---


### Build/Packaging - Shared Runtime Shader Staging Contract

WRONG:
Owning GLSL -> SPIR-V compilation under `Sandbox` while `GenesisEditor` only stages fonts, which makes fresh editor builds and output-folder launches depend on a pre-existing source-root `Shaders/` directory.

CORRECT:
Own runtime shader compilation under the shared renderer build path and stage the compiled `Shaders/` pack into every runnable output that needs Vulkan shaders, including `GenesisEditor`.

RULE:
Runtime shader compilation/staging is renderer-owned build infrastructure, not a single consumer target detail. Do not make editor launches depend on Sandbox or on leftover source-root shader artifacts.

---


### Editor/Terrain - Active Brush Drag Continuity Contract

WRONG:
Requiring viewport hover to remain true for every terrain brush application frame after the stroke has already started, which lets ImGui hover/capture state flicker stop live terrain mutation until mouse release compacts the undo command.

CORRECT:
Use viewport hover to start a terrain stroke, then let the active stroke continue applying while the mouse is held as long as the terrain raycast remains valid and the Terrain tool still owns the interaction.

RULE:
Terrain brush drag continuity is owned by the active stroke state, not by per-frame viewport hover alone.

---


### Editor/Terrain - Brush Dirty Rebuild Prioritization Contract

WRONG:
Dirtying only the exact edited samples and leaving the terrain rebuild cursor far from the brush region, or trying to fix seam presentation by rebuilding an entire connected dirty island in one frame.

CORRECT:
Expand terrain brush dirty bounds by the normal dependency radius and move the queued rebuild cursor to the edited dirty region. Let the existing per-frame terrain rebuild budget handle the prioritized chunks and renderer cache invalidation.

RULE:
Terrain brush edits must prioritize the edited dirty chunk range without bypassing the paced rebuild budget. Do not rebuild an unbounded connected dirty chunk island during sculpting.

---


### Editor/Terrain - Brush Undo Stroke Compaction Contract

WRONG:
Recording terrain brush undo history per frame or snapshotting the full heightmap, which bloats history, duplicates samples as the cursor revisits them, and breaks the one-drag-one-command editor contract.

CORRECT:
Keep terrain height undo at the existing `Scene::ApplyTerrainBrush(...)` mutation seam by recording each touched sample's original height once during the drag, compacting the stroke into one delta command on mouse release, and letting undo/redo restore those samples while marking only the stored overlap bounds dirty for `TerrainSystem` to rebuild later.

RULE:
Terrain height undo/redo must be stroke-scoped and delta-only. Do not copy the full heightmap or rebuild terrain immediately inside undo commands.

---


### Editor/Terrain Paint + Foliage - Stroke Delta Undo Ownership Contract

WRONG:
Capturing terrain paint and foliage edits as per-frame undo commands (or full-array snapshots) and applying undo/redo by forcing immediate terrain mesh or foliage batch rebuilds.

CORRECT:
Capture terrain paint and foliage edits per drag stroke at the scene mutation seam using callbacks, store only changed paint pixels plus added/removed foliage instances, and let undo/redo restore those deltas while only marking weightmap/foliage dirty.

RULE:
Terrain paint and foliage undo/redo must be one-command-per-stroke and delta-only. Undo/redo commands must not rebuild terrain geometry, upload textures, or rebuild foliage batches directly.

---


### Rendering/Terrain - Runtime Mesh Byte Replacement Cache Contract

WRONG:
Replacing generated terrain mesh bytes under a stable runtime asset handle, then invalidating only parsed CPU mesh-view caches while leaving renderer-resident GPU vertex/index buffers keyed by the same mesh handle alive.

CORRECT:
When terrain rebuilds update runtime mesh bytes for an existing chunk handle, invalidate both the CPU mesh-view cache and the renderer's resident bindless mesh cache before the next submission so changed height vertices are uploaded again.

RULE:
Generated runtime mesh handles with mutable byte payloads must invalidate every downstream cache keyed by that handle, including renderer GPU residency caches, not just asset parsing caches.

---


### Editor/Viewport - Wireframe Debug Draw Routing Contract

WRONG:
Updating the `Debug Views` menu state for `Wireframe` and `Edged Faces`, but only assigning renderer `debugDrawMode` in the terrain chunk submission path, leaving ordinary mesh draws at `DebugDrawMode::None` so the wire overlay pass renders nothing in most scenes.

CORRECT:
Treat viewport topology debug modes as mesh-submission behavior, not terrain-only behavior. Route `Wireframe` through an explicit overlay-only wire draw for every eligible mesh, and for `Edged Faces` keep the normal fill draw plus a second wire overlay draw when the renderer needs distinct face and edge presentation.

RULE:
If a viewport debug mode relies on renderer debug draws, every eligible mesh submission path must opt into that mode. Do not gate global viewport debug behavior on terrain-only or other specialized submission overrides.

---


### Editor/Terrain - Topology Debug Draw State Contract

WRONG:
Setting a terrain topology debug draw mode and debug color early in submesh submission, then allowing the generic material/default draw setup to overwrite the debug color or resolve normal materials afterward.

CORRECT:
Treat terrain topology debug draws as an explicit render mode. Preserve their unlit color and texture state, skip normal material resolution, and let the renderer consume the debug draw mode to choose fill/edge behavior.

RULE:
Terrain `Wireframe` and `Edged Faces` debug views must not pass through normal material defaulting after their debug draw state is assigned.

---


### Scene/Terrain - Dirty Rebuild Ownership Contract

WRONG:
Calling terrain mesh rebuild helpers directly from scattered editor/runtime seams and clearing terrain runtime mesh state on rebuild failure, which bypasses the dedicated dirty-rebuild ownership path and can hide retryable failures behind lost chunk handles.

CORRECT:
Keep heightmap-to-mesh generation separate from one `TerrainSystem` rebuild seam that scans dirty terrains, respects `autoRebuild`, exposes one manual rebuild entry point, rebuilds only dirty chunks up to the per-frame budget, logs rebuild attempts/failures, and only clears chunk dirty state after a successful upload.

RULE:
Terrain dirty rebuild ownership must live in `Scene::TerrainSystem`. Failed terrain rebuilds must preserve existing runtime chunk mesh handles and keep chunk `dirty = true` so the terrain can retry next frame or on manual rebuild.

---


### Scene/Terrain - Creation Rebuild Budget Contract

WRONG:
Calling the manual full-terrain rebuild path during editor terrain creation, or resyncing terrain presentation every frame just because chunks are dirty, which pushes all chunk generation/upload and repeated collider dirties onto the editor UI frame.

CORRECT:
Create terrain by initializing height/chunk data and leaving chunks dirty for the budgeted `TerrainSystem::Update(...)` path. Resync material/collider presentation only when presentation inputs change or chunk metadata needs initialization, not while terrain geometry is merely waiting for paced rebuild.

RULE:
Terrain creation must enter the dirty-chunk rebuild queue instead of synchronously rebuilding all chunks. Dirty terrain geometry must not trigger per-frame collider/material presentation resync.

---


### Scene/Terrain - Rebuild Cache Invalidation Contract

WRONG:
Clearing all parsed mesh-view caches whenever a budgeted terrain chunk rebuilds, and restarting dirty-chunk scans from the first chunk every frame, which makes terrain frame time grow as more chunks become valid.

CORRECT:
Return the rebuilt terrain chunk mesh handles from the rebuild system, invalidate only those parsed mesh-view cache entries, and track pending chunk rebuild count plus a rebuild cursor on the terrain component so clean terrain has no per-frame chunk scan.

RULE:
Budgeted terrain rebuilds must use targeted cache invalidation and queued chunk traversal. Do not clear global mesh caches or rescan all clean terrain chunks for ordinary chunk rebuild progress.

---


### Scene/Rendering - Generic Mesh LOD Fallback Contract

WRONG:
Selecting static-mesh or terrain LOD levels with duplicated per-system heuristics and assuming selected LOD meshes are always valid, which causes LOD flicker and silent mesh drops when higher LOD entries are missing/unloaded.

CORRECT:
Use one shared distance+hysteresis selector (`SelectLODByDistance`) across mesh and terrain paths, and always fallback from selected LOD toward `LOD 0` when resolving render meshes.

RULE:
All mesh-family LOD paths must share one selection helper and must never hard-fail on an invalid selected LOD; fallback toward lower indices until a valid mesh is found.

---


### Editor/Terrain - Chunk Bounds Submission Contract

WRONG:
Submitting generated terrain chunks through the generic no-submesh-bounds fallback, which recomputes local bounds by walking every index and vertex in every visible terrain chunk each editor frame.

CORRECT:
Derive terrain chunk local bounds directly from `TerrainComponent` dimensions and `TerrainChunk` sample ranges, then pass those bounds into editor submission for frustum culling and selection registration.

RULE:
Editor terrain submission must not reconstruct generated chunk bounds from mesh buffers every frame. Terrain chunk bounds are metadata-derived and should stay O(1) per chunk.

---


### Scene/Terrain - Chunk Seam Normal Contract

WRONG:
Computing chunk vertex normals only from triangles generated inside each chunk, which makes shared border vertices receive different lighting on adjacent chunks even when positions line up.

CORRECT:
Generate chunk geometry from the local chunk region, but compute border vertex normals from neighboring global terrain samples so both chunks derive the same normal for the shared seam vertex.

RULE:
Chunked terrain meshes must derive seam vertex normals from global heightfield neighbors, not only the faces present inside one chunk mesh.

---


### Terrain - Heightmap Mesh Dimension Ownership Contract

WRONG:
Keeping terrain width/length ownership split between generated terrain vertex positions and `TransformComponent::localScale`, which double-scales rendered terrain and leaves copied terrains aliasing stale runtime mesh handles.

CORRECT:
Own terrain footprint dimensions in the generated terrain mesh local positions, keep entity transform scale for authored extra scaling only, and invalidate copied runtime terrain mesh handles so each terrain instance rebuilds its own mesh payload.

RULE:
Heightmap terrain width/length belong to terrain mesh generation, not the default terrain entity scale. Terrain component copies must never retain another instance's runtime mesh handle.

---


### Editor/Toolbar - Tool Panel Startup Ownership Contract

WRONG:
Restoring Terrain/Foliage panel visibility directly from saved panel layout prefs and treating embedded panel previews as the primary terrain preview surface, which lets tool-owned panels reopen on startup even though `Selection Tool` is the default and splits preview feedback away from the viewport.

CORRECT:
Reassert `Selection Tool` ownership after loading panel layout prefs so tool-owned panels start closed, and keep terrain preview feedback in the viewport overlay path while the panel only configures the preview state.

RULE:
Panels owned by editor tools must not override the default tool on startup; restore the tool state first, and keep interactive scene previews in the viewport rather than duplicating them inside configuration panels.

---


### Editor/Viewport - Tool-Owned Selection Gating Contract

WRONG:
Leaving viewport click-pick, drag-box selection, or icon/entity hit testing active for `Terrain Tool` and `Foliage Tool`, which lets non-selection tools keep changing entity selection while the user is trying to paint, sculpt, or place content.

CORRECT:
Treat viewport entity selection as `Selection Tool` ownership. Pass the active-tool gate into `ViewportPanel`, cancel any in-flight selection drag when selection becomes disallowed, and keep terrain brush previews active in both Build and Paint tabs so tool feedback stays visible when selection is intentionally disabled.

RULE:
Viewport entity selection and selection-drag behavior must be gated by the active toolbar tool. Terrain/Foliage tool interaction may preview or author scene content, but it must not keep the normal entity-selection path alive.

---


### Physics/Gameplay - Fixed-Step Body Presentation Contract

WRONG:
Letting frame-rate camera/render updates sample raw `PhysicsBodyComponent` or character-controller transforms immediately after fixed-step writes, which presents stepwise motion as visible camera jitter.

CORRECT:
Keep simulated body/controller transforms authoritative for fixed-step simulation, restore them before each fixed tick, then apply interpolation/extrapolation only as a presentation overlay between fixed ticks using the frame accumulator alpha.

RULE:
Physics-body smoothing must live at the simulation-to-presentation seam. Do not make camera follow systems sample unsmoothed fixed-step transforms or overwrite the authoritative simulation pose permanently.

---


### Rendering/Terrain Paint - Unresolved Layer Fallback And Slot Parity Contract

WRONG:
Defaulting visible unresolved terrain layers to pure white in draw-prep metadata and falling back to generic material texture indices when albedo asset resolution fails, which can make higher paint slots (B/A) appear as white spots even though weight channels are correct.

CORRECT:
Keep fixed-slot RGBA processing identical for layers 0-3, preserve invalid albedo indices when layer texture resolution fails, and render unresolved visible layers with explicit non-white fallback (layer debug color or base color) while guarding shader sampling against invalid/out-of-range bindless indices.

RULE:
Terrain paint layer visibility bugs must be debugged as a full CPU+GPU contract: slot/channel mapping, per-slot metadata packing, and shader index validity checks must agree for all 4 fixed RGBA slots. Never treat unresolved layer textures as implicit white.

---


### Editor/Assets - Quit Must Preempt Blocking Reimport Work

WRONG:
Polling `Window::ShouldClose()` only after running synchronous asset hot-reload work on the editor main thread, so pending `AssetImporter::PumpCompleted()` work can block close for up to the importer timeout and make the editor look hung.

CORRECT:
Honor the window-close request immediately after `BeginFrame()` input sync, before any synchronous reimport/import pumping or other blocking editor-maintenance work runs on the UI thread.

RULE:
Editor close handling must preempt synchronous asset reimport work. Do not put blocking importer execution ahead of the quit path in the main frame loop.

---


### Editor/Scene - Loaded Registry Finalization Contract

WRONG:
Letting startup/open/restore paths install a deserialized registry into the editor world without running one shared post-load finalization step, which leaves linked animator controllers stale and skeletal bindings invalid until later frame updates happen to repair them.

CORRECT:
Every editor path that installs a loaded registry must immediately run one shared finalization seam that repairs mesh collision metadata, ensures scene-settings entities, reloads linked controller sources only when that path should treat source assets as authoritative, and refreshes skeletal animation bindings before rendering or simulation.

RULE:
Deserialized editor worlds must be finalized immediately at the load seam; do not rely on later frame ticks to make a loaded scene render-valid.

---


### Rendering/Editor - ImGui Texture Removal Must Not Outlive The Backend

WRONG:
Calling `ImGui_ImplVulkan_RemoveTexture()` from late renderer cleanup after `ShutdownImGui()` has already destroyed the ImGui Vulkan backend and descriptor pool. Cached runtime/editor texture handles can then hang or misbehave during editor exit while renderer teardown is still in progress.

CORRECT:
Only remove ImGui Vulkan texture descriptors while the ImGui backend is initialized. After `ShutdownImGui()`, cleanup should just clear cached descriptor handles and continue releasing the underlying Vulkan resources.

RULE:
Renderer shutdown must treat ImGui descriptor removal as a live-backend operation. Do not call ImGui Vulkan texture APIs after the ImGui backend or descriptor pool has been shut down.

---


### Physics - Mesh Triangle World Cache Transform Contract

WRONG:
Invalidating cached world-space mesh collision triangles only from `TransformComponent::version`, which can miss editor/runtime frames where root local TRS changed before the transform version was bumped.

CORRECT:
Invalidate mesh triangle collision/query caches from the effective world matrix used to transform vertices, while still tracking transform version and mesh source identity.

RULE:
Mesh triangle collision caches must rebuild whenever the effective world transform matrix changes; version counters alone are not sufficient for scaled mesh collision correctness.

---


### Physics/Gameplay - Character Controller Child Capsule Contract

WRONG:
Requiring `CharacterControllerComponent`, `TransformComponent`, and capsule `ColliderComponent` to live on the same entity, which makes clean root-plus-child-capsule character prefabs leave the root at its authored origin while gameplay appears to collide from the wrong place.

CORRECT:
Let the controller entity own movement state and resolve its active capsule shape from either its own capsule collider or an attached child capsule collider; movement writes the controller/root transform by the shape center delta and excludes both root and shape entities from self-collision queries.

RULE:
Character controller movement must support root-owned controller prefabs with child capsule colliders; do not assume the controller transform and physical capsule are always the same entity.

---


### Physics/Gameplay - Character Controller Capsule Center Offset Contract

❌ WRONG:
Treating `TransformComponent::localPosition` as the character capsule center after collider fitting/authoring introduced non-zero `ColliderComponent::centerOffset`, which makes play-mode sweeps, grounding, and overlap recovery operate from the wrong position.

✅ CORRECT:
Derive the character sweep center from `localPosition + transformed(centerOffset)` using current local rotation/scale, and after movement write `localPosition` back as `center - transformed(centerOffset)` so the collider center remains authoritative.

RULE:
Character controller movement, grounding, and snap logic must honor `ColliderComponent::centerOffset`; do not assume the entity transform translation is the capsule center.

---


### Physics/Gameplay - Orbit Camera Movement Basis Pose Contract

❌ WRONG:
Reconstructing third-person character movement basis from `OrbitCameraComponent::yaw` before using the active camera entity's resolved world pose, which can make locomotion feel inverted relative to the camera view when the presented camera basis and authored orbit state drift.

✅ CORRECT:
Resolve planar forward/right from the active play camera transform first, and for orbit-controlled rigs keep `OrbitCameraComponent::yaw` only as a fallback when the camera pose basis is unavailable. Preserve `OrbitCameraSystem` as the sole transform writer.

RULE:
Third-person locomotion must use the active camera pose the player actually sees; orbit authored yaw is fallback state for basis recovery, not the preferred movement basis when a resolved camera pose exists.

---


### Physics/Gameplay - Character Visual Facing Offset Contract

❌ WRONG:
Writing absolute rotate-to-move yaw directly onto a controller-driven entity that already carries an authored local yaw correction for its imported character mesh, which strips the visual facing offset and makes the rendered character appear to turn opposite the requested direction.

✅ CORRECT:
Preserve authored character visual-facing correction as an explicit controller-facing yaw offset, subtract it when computing logical movement-facing yaw, and add it back when writing the visible entity rotation.

RULE:
Controller rotate-to-move should drive logical movement-facing yaw, not erase imported-character visual yaw corrections. If a character asset needs a mesh-facing offset, represent it explicitly at the controller seam.

---


### Editor/Animation - Graph-Centric Authoring Fusion Contract

❌ WRONG:
Keeping animation authoring split into parallel subpanels/tabs (graph/state-machine/blend-tree) while also duplicating create-state controls outside the graph.

✅ CORRECT:
Keep one fused Animation System surface where graph interactions are primary: state creation comes from graph right-click actions, state nodes are directly draggable, entry state is explicitly chosen, and state-machine parameter/transition-condition controls live in state details.

RULE:
Animation authoring UX must stay graph-centric and fused; avoid reintroducing detached tab workflows or duplicate non-graph create-state entry points.

---


### Editor/Animation - State Graph Creation Uniqueness Contract

❌ WRONG:
Creating new State Graph nodes with indistinguishable defaults (shared generic labels, cloned legacy state-machine payload, and overlapping spawn coordinates), which makes multiple authored subgraphs appear as a single graph in the panel.

✅ CORRECT:
Create each State Graph with collision-safe unique IDs, a unique user-visible label, independent initial state-machine data, and non-overlapping placement. Only auto-wire Output Pose when it has no existing incoming link.

RULE:
State Graph creation must preserve identity clarity (ID + label + placement + independent data) so each created subgraph is visibly and behaviorally distinct.

---


### Editor/Animation - State Graph Output Pose Wiring Contract

❌ WRONG:
Treating subgraph endpoint visuals as a passive `Exit` marker while runtime still emits pose without explicit output wiring, so users cannot control whether a state contributes to final pose output.

✅ CORRECT:
Represent the endpoint as `Output Pose`, author explicit state->Output Pose links, and gate runtime pose emission on that link. If the active state has no output link, emit no clip output.

RULE:
State graph pose emission must be explicit: only states linked to `Output Pose` are allowed to drive animation output.

---


### Editor/Animation - State Graph Initial Output Pose Seed Contract

❌ WRONG:
Creating new states inside a `StateGraphNode` without any `state -> Output Pose` link, which lets condition-driven transitions enter states that serialize and evaluate correctly but still emit no pose.

✅ CORRECT:
When a state graph receives a newly authored state, seed the corresponding `Output Pose` link immediately. If earlier serialized formats shipped with the broken default, repair those legacy payloads during load behind a version gate instead of re-adding links unconditionally forever.

RULE:
State graph authoring must not default new states to a hidden non-emitting configuration; preserve the explicit `Output Pose` contract by authoring the link up front, and keep any compatibility repair version-gated so future intentional unlinks remain valid.

---


### Editor/Animation - Root State Graph Node Lifecycle Contract

❌ WRONG:
Adding rename/delete actions in reusable graph UI without propagating changes to owned subgraph containers, or deleting subgraphs directly during canvas draw in a way that invalidates active graph references.

✅ CORRECT:
Route rename/delete through panel ownership callbacks so state-graph node rename updates subgraph labels, and delete removes node + owned subgraph data with deferred graph-container erasure after draw completes.

RULE:
Root graph node lifecycle actions must preserve data ownership and draw-time reference safety for `StateGraphNode` + subgraph assets.

---


### Editor/Animation - Graph Canvas Wheel + Rename Ownership Contract

❌ WRONG:
Relying on partial wheel handling (vertical-only) and callback-only rename side effects, which can let parent panel scrolling leak through canvas hover and make node rename appear non-functional when callback constraints short-circuit.

✅ CORRECT:
Consume both wheel channels while graph canvas is hovered, and apply node label rename at graph-editor ownership first, then run panel callback for metadata synchronization.

RULE:
Graph input ownership must fully consume hovered canvas wheel intent, and node rename must always update the node label even if metadata callbacks reject extra side effects.

---


### Editor/Animation - Graph Canvas Child Wheel Forwarding Contract

❌ WRONG:
Opening the graph-hosting child window with `ImGuiWindowFlags_NoScrollWithMouse`, which forwards hovered wheel input to the parent Animation System panel even when the nested graph canvas is zooming locally.

✅ CORRECT:
Keep the graph-hosting child window from forwarding wheel input upward; the hovered graph canvas should retain wheel ownership inside the canvas and handle zoom without moving the parent panel.

RULE:
Animation graph host child windows must not forward mouse-wheel input to ancestor panels while the hovered canvas owns zoom behavior.

---


### Editor/Animation - Graph Rename Popup Lifecycle Contract

❌ WRONG:
Opening the rename popup directly from inside the active node context popup menu, which can make `Right click -> Rename` appear to do nothing due to popup lifecycle/nesting behavior.

✅ CORRECT:
Capture rename intent from the context menu, close that popup, then open the rename popup on the next frame.

RULE:
When one ImGui popup action should open another popup, defer the second popup open until after the first popup closes.

---


### Editor/Animation - State Graph Rename Persistence Contract

❌ WRONG:
Treating the visible root-graph node label as the only rename target while the authoritative `StateGraphNode` cache has no name field and rebuild paths recreate state-graph metadata from hardcoded defaults.

✅ CORRECT:
Persist state-graph display name in `StateGraphNode`, build graph nodes from that field, and preserve/recover it during animation-graph cache rebuilds and default seeding.

RULE:
State Graph rename must live in the authoritative animation graph data model, not only in transient graph-node UI state.

---


### Editor/Animation - Graph Authored State Motion Contract

❌ WRONG:
Restricting root graph output to `StateGraphNode` only and storing every state's motion inline in the state-machine record, which prevents direct root-pose authoring and blocks Unreal-style per-state motion graphs.

✅ CORRECT:
Support reusable graph-backed pose-source nodes (`Direct Clip`, `Blend 1D`, `Blend 2D`) in generic graph canvases, and let `Create State` allocate a nested motion graph with its own `Output Pose`. Preserve inline state blend-tree data only as compatibility fallback for older assets that do not own a motion graph yet.

RULE:
Root animation output and authored state motion should resolve through graph-owned pose nodes when present; flat per-state blend-tree payloads are compatibility fallback, not the primary authoring path.

---


### Editor/Animation - State Graph Machine Persistence Contract

❌ WRONG:
Rebuilding `stateGraphNodes` only from generic `GraphNode` layout and serializing only the legacy `animator.stateMachine`, which erases `StateGraphNode::stateMachine` payloads and makes graph-backed state machines reload empty or fall back to T-pose.

✅ CORRECT:
Persist every `StateGraphNode::stateMachine` as part of `.ganimator` node-graph data, preserve those payloads across animation-graph cache rebuilds, and keep the first/root state graph synchronized with the legacy `animator.stateMachine` fallback.

RULE:
Graph-backed state-machine authoring data must be serialized and rebuilt as first-class `StateGraphNode` payloads; generic graph layout caches must not erase state-machine contents.

---


### Editor/Animation - Motion Graph Subtitle Source Contract

❌ WRONG:
Rendering a state-node summary from legacy inline `state.blendTree` fields even when `motionGraphId` is the authoritative authored source, which makes graph-authored states display `<no clip>` despite a valid connected pose-source clip.

✅ CORRECT:
When a state owns `motionGraphId`, resolve the motion graph's connected pose-source node and build the canvas subtitle from that graph-authored blend-tree payload instead of the stale inline fallback.

RULE:
Animation authoring UI summaries must resolve state motion from the same graph-authored source that runtime evaluation uses.

---


### Editor/Animation - State Graph Output Marker Transition Contract

❌ WRONG:
Encoding state-graph `Output Pose` links as transitions to `kOutputPoseStateIndex = -2`, then feeding them through the generic transition selector as if they were normal state-to-state transitions.

✅ CORRECT:
Treat `toStateIndex == kOutputPoseStateIndex` as an output-emission marker only: it may gate `HasStateOutputPoseLink(...)`, but it must be excluded from runtime transition selection and target-state clamping.

RULE:
State-graph `Output Pose` links are not playable transitions. Runtime transition selection must never normalize or execute them as real state changes.

---


### Editor/Animation - Standalone Controller Live Sync Contract

❌ WRONG:
Editing a `.ganimator` in standalone Asset Browser mode without pushing the updated authored controller back into scene entities that reference the same `controllerAssetId`, leaving the viewport to simulate stale in-scene animator data.

✅ CORRECT:
When a standalone controller source is opened or saved, resolve its `controllerAssetId` and refresh linked entity animators from that authored source so standalone editing and viewport simulation stay on the same controller data.

RULE:
Asset Browser standalone controller editing must not drift from controller-linked entity animators; source-authoring and live scene simulation need an explicit refresh path.

---


### Editor/Animation - Scene Open Controller Source Authority Contract

❌ WRONG:
Keeping the serialized in-scene `AnimatorComponent` payload on scene open whenever it is non-empty, even when the animator has a valid `controllerAssetId` pointing at an authored `.ganimator` source.

✅ CORRECT:
On scene open, treat the linked `.ganimator` controller as authoritative and rehydrate the entity animator from that source even if the serialized scene payload is non-empty. Keep save, prefab, and play-mode clone paths on empty-only hydration so they preserve the current in-memory authoring before explicit persistence.

RULE:
Scene open must treat valid `controllerAssetId` animator sources as authoritative over serialized scene animator payloads.

---


### Editor/Animation - Play Mode Controller Hydration Contract

❌ WRONG:
Cloning the editor registry into the play-mode runtime world without hydrating controller-linked animators from their `.ganimator` sources, even though scene open/save and prefab flows already do that hydration.

✅ CORRECT:
After creating the runtime registry clone for play mode, run the same linked-controller hydration pass used by other clone/load flows before gameplay world initialization begins.

RULE:
Every world-clone/bootstrap path that can simulate animators must hydrate controller-linked `AnimatorComponent`s before runtime evaluation starts.

---


### Editor/Transform - Inspector Rotation Euler Feedback Contract

❌ WRONG:
Decomposing entity transform quaternions to Euler every inspector frame, then recomposing while the same rotation field is being edited.

✅ CORRECT:
Cache inspector Euler values for the active entity while the rotation widget is being edited, only resync cached Euler from quaternion when selection changes or rotation is externally modified, and apply user edits as quaternion deltas (not absolute Euler recomposition). Keep yaw delta on a stable up axis to avoid high-angle direction inversion.

When converting quaternion back to Inspector Euler display, evaluate equivalent Euler representations and choose a continuity-preserving / low-cross-axis-spill representation so single-axis intent (for example yaw-only 180 deg) does not surface as large values on unrelated axes.

RULE:
Inspector transform rotation editing must avoid per-frame quaternion->Euler->quaternion feedback loops and absolute Euler writeback near singularities; use cached Euler display + quaternion delta writes with stable yaw-axis handling.

Inspector Euler display must preserve axis intent across equivalent Euler solutions; avoid presenting mathematically equivalent but misleading axis-spill triples for single-axis rotations.

---


### Editor/Flow Graph - Rotation Pin Euler Feedback Contract

❌ WRONG:
Decomposing `Rotation` pin quaternion defaults to Euler every graph frame, then recomposing while the same Flow Graph pin widget is being edited. Quaternion setter and additive-rotation nodes can look broken because the authored default drifts or snaps under the cursor.

✅ CORRECT:
Cache Euler display state per `Rotation` pin while the widget is active, only resync the cached display when the stored quaternion changes externally, choose the continuity-preserving equivalent Euler triple when converting quaternion storage back to UI degrees, and apply authored Euler edits as quaternion deltas with stable yaw-axis handling instead of absolute Euler recomposition.

RULE:
Flow Graph `Rotation` pin editing must avoid per-frame quaternion->Euler->quaternion feedback loops and absolute Euler writeback near singularities. Keep quaternion storage authoritative and runtime quaternion-native, but present/edit pin defaults through cached Euler display values plus quaternion-delta writes with continuity-preserving remapping.

---


### Scene/Flow Graph - Multi-Word Pin Names Must Round-Trip Through .gscript

❌ WRONG:
Serializing Flow Graph pin names as plain whitespace-delimited tokens in `.gscript`. Multi-word pins such as `Delta Rotation`, `Angle Degrees`, `Action Name`, and `Parameter Name` reload with truncated names, so runtime exact-name lookups fail and nodes fall back to default values or identity rotations.

✅ CORRECT:
Serialize pin names in a format that preserves spaces, and keep the loader backward-compatible so previously saved graphs still recover the full pin name from legacy lines when possible.

RULE:
Flow Graph runtime resolves pins by exact authored name. `.gscript` pin serialization must preserve multi-word names losslessly across save/load, or any node with spaced pin labels will execute with missing inputs.

---


### Editor/Asset Browser - Icon Mapping Contract

❌ WRONG:
Treating the Asset Browser's thumbnail icon resolver as if generic file fallback were sufficient for newly added asset-specific artwork, leaving audio extensions, animation assets, or `.ganimator` controller sources mapped to the default file icon even after dedicated icons were added.

✅ CORRECT:
Keep `AssetBrowserPanel::ResolveIconKind` aligned with the supported icon set in `EditorIconManager`, including explicit handling for audio file extensions plus `GenaAssetType::Animation` and `GenaAssetType::Animator`, and let the icon manager prefer newly introduced icon filenames while keeping compatibility fallbacks.

RULE:
When adding or replacing Asset Browser artwork, update both the icon loader candidates and the entry-to-icon-kind mapping so the new icon can actually appear for the intended asset classes.

---


### Runtime/Editor Scripting - Public Animator Variable Exposure Contract

❌ WRONG:
Exposing Lua script variables only after Play-mode runtime load, keeping animator controller references outside script variable channels, or failing to persist script-authored variable overrides in scene serialization.

✅ CORRECT:
Support edit-mode script-variable discovery from Lua module defaults (`Public`/`Private`/`PublicAnimators`) in Inspector, allow `.ganimator` drag-drop assignment into script public animator variables, and persist per-script public/private numeric plus public animator path maps in scene save/load.

RULE:
Lua script authoring variables must be visible and editable in Inspector outside Play mode, and all script-variable channels must round-trip through scene serialization.

---


### Editor/Animation - Controller Source Persistence Contract

❌ WRONG:
Allowing Animation System authoring changes (parameters/state graph) to live only in entity runtime/editor component state while linked controller source assets (`.ganimator`) are never written during save flows.

✅ CORRECT:
When an animator references a valid `controllerAssetId`, scene-save flow must resolve that controller source path from `AssetDatabase` and persist the serialized animator graph payload to the linked `.ganimator` file.

RULE:
Animator controller-authoring data linked by `controllerAssetId` must be persisted to `.ganimator` during scene save to keep source assets and scene references in sync.

---


### Editor/Animation - Prefab Export Controller Source Persistence Contract

❌ WRONG:
Persisting linked animator controller source assets only from scene save, while prefab export serializes a cloned subtree without writing the referenced `.ganimator` source files.

✅ CORRECT:
Prefab export must also persist linked `.ganimator` controller data for the exported subtree by reusing the same controller-source writer used by scene save.

RULE:
Any save flow that can serialize authored animators with valid `controllerAssetId` values must also write the linked `.ganimator` source assets, not just `.gscene` save.

---


### Editor/Animation - Controller-Linked Animator Hydration Contract

❌ WRONG:
Treating `AnimatorComponent.controllerAssetId` as sufficient persistence on its own, while scene/prefab load or asset-assignment paths leave the component authoring graph empty and later save flows serialize that empty graph back into the linked `.ganimator` source.

✅ CORRECT:
When an animator has a valid `controllerAssetId` but no authored graph data loaded, hydrate the component from the linked `.ganimator` before editing, instantiating prefabs, serializing scenes/prefabs, or writing source assets.

RULE:
Controller-linked animators must never be saved from an authoring-empty component; load the linked `.ganimator` first and preserve `AnimatorComponent` coverage in every manual prefab instantiate/copy path.

---


### Editor/Animation - Controller Source Save Candidate Selection Contract

❌ WRONG:
Deduplicating linked controller source writes by `controllerAssetId` using the first animator encountered in the registry, which lets stale or authoring-weaker duplicates overwrite `.ganimator` files and strip newer state motion graphs or clip assignments.

✅ CORRECT:
When multiple entities reference the same controller, choose the richest authored animator payload (state-graph/state-machine/motion/clip coverage), and never write a controller source from an authoring-empty payload without first rehydrating from the linked source.

RULE:
Linked `.ganimator` save flows must select a deterministic, authoring-rich controller candidate per `controllerAssetId`; first-match dedupe is unsafe.

---


### Editor/Animation - Graph-Authored BlendTree Edit Routing Contract

❌ WRONG:
Keeping Blend Tree panel controls active for graph-authored states when no editable output pose-source node is resolvable, or syncing legacy fallback `state.blendTree` before graph-tree UI edits are applied.

✅ CORRECT:
For graph-authored states, Blend Tree panel must either edit the resolved output pose-source node or block edits with explicit guidance to Animation System. When graph edits are active, mirror fallback `state.blendTree` only after UI writes are complete.

RULE:
Blend tree authoring must never silently write to legacy fallback while runtime evaluates `motionGraphId`; no-op clip assignment paths are forbidden.

---


### Scene/Animation - Ganimator Transactional Persistence Contract

❌ WRONG:
Writing `.ganimator` files directly in-place without backup, write verification, or destructive-change guardrails, allowing a bad save path to permanently erase authored state graphs, pose nodes, and clip assignments.

✅ CORRECT:
Persist `.ganimator` through a transactional writer: create a backup of the previous file, write to a temp file, verify load/parse roundtrip, then replace destination; reject high-risk authoring regressions (severe score drop, graph/state payload collapse) instead of committing them.

RULE:
Controller source persistence must be failure-safe by default. `.ganimator` writes may fail closed, but they must never silently destroy previously authored data.

---


### Editor/Animation - Standalone Controller Editing Visibility Contract

❌ WRONG:
Keeping Animation System authoring data visibility tied only to `state.selectedEntity` + `AnimatorComponent`, so double-clicking a `.ganimator` opens the panel but does not expose its parameters/graph unless an entity is also selected.

✅ CORRECT:
Animation System must support a standalone controller-asset mode that loads `.ganimator` payloads directly, allows save back to source, and provides an explicit switch back to selected-entity animator editing.

RULE:
Animator source assets opened from Asset Browser must be fully editable without entity-selection dependency.

---


### Editor/Animation - Canvas Context Popup Trigger Contract

❌ WRONG:
Using `BeginPopupContextWindow(..., ImGuiPopupFlags_NoOpenOverItems)` on a graph canvas fully covered by an `InvisibleButton`, which keeps the pointer over an item and prevents popup opening.

✅ CORRECT:
Open the canvas popup explicitly on right-click when hovering empty graph space, then render it with `BeginPopup(...)`; suppress canvas popup when a state node is hovered so node context menus keep priority.

RULE:
For full-surface graph canvases, do not rely on `NoOpenOverItems` popup helpers; use explicit open conditions tied to canvas/node hover ownership.

---


### Editor/Animation - Canvas Input Ownership Contract

❌ WRONG:
Making the graph background a clickable full-canvas `InvisibleButton`, which can capture active mouse ownership and prevent overlapping state-node widgets from receiving left-click select/drag interactions.

✅ CORRECT:
Use a non-clickable canvas coverage item (or equivalent bounds test) for hover math, and keep click ownership on node widgets for selection/drag while reserving canvas clicks for empty-space actions.

RULE:
Graph background hit areas must never steal primary click ownership from state nodes.

---


### Editor/Animation - Canvas Wheel Ownership Contract

❌ WRONG:
Allowing animation graph canvas wheel zoom to bubble into parent panel scroll, so zoom-out gestures scroll the whole panel even when the cursor is over the graph.

✅ CORRECT:
Claim `ImGuiKey_MouseWheelY` and `ImGuiKey_MouseWheelX` on the hovered canvas item (`ImGui::SetItemKeyOwner(...)`) before applying zoom, then keep local zoom handling scoped to the hovered graph canvas.

RULE:
When canvas zoom is bound to the mouse wheel, the hovered graph item must explicitly own wheel input; child-window flags alone are not sufficient to stop parent panel scrolling.

---


### Editor/Animation - Canvas Hover Source Contract

❌ WRONG:
Claiming wheel ownership on a canvas item but deciding whether to zoom from child-window hover checks instead of the hovered canvas item itself, which can leave subgraph canvases leaking wheel intent to ancestor panel scrolling.

✅ CORRECT:
Use the same canvas coverage item for both wheel ownership and hover gating, for example by calling `ImGui::IsItemHovered(...)` immediately after the canvas item before applying zoom.

RULE:
Canvas wheel ownership and hover detection must be sourced from the same hovered canvas item; window-hover heuristics are not a valid substitute.

---


### Editor/Animation - Canvas Key Owner Item Identity Contract

❌ WRONG:
Calling `SetItemKeyOwner(...)` on a passive layout item such as `Dummy`, which provides bounds but not the real interactive item identity needed for reliable canvas wheel ownership.

✅ CORRECT:
Bind canvas wheel ownership to an actual hovered input item with a stable ID, such as an overlap-safe `InvisibleButton`, and let node widgets overlap it explicitly when needed.

RULE:
Canvas wheel key ownership must target a real input item ID; passive layout items are not a valid ownership anchor.

---


### Editor/Animation - Transition Link Intent + Cancel Contract

❌ WRONG:
Starting transition linking implicitly on every state right-click and leaving pending-link mode active when users right-click empty canvas or click outside the graph.

✅ CORRECT:
Start linking only from explicit state context action (`Start Transition Link`) and provide clear cancellation paths (right-click empty canvas while linking, or any click outside the graph canvas).

RULE:
Graph link creation must be intentional and always cancellable without creating unintended transitions.

---


### Scene/Animation - Graph Root Output + Legacy Machine Parity Contract

❌ WRONG:
Letting graph-backed animators load/save/runtime-evaluate without a valid root `Output Pose` wiring contract, or allowing `StateGraphNode` data to drift from the legacy `AnimatorComponent::stateMachine` fallback payload.

✅ CORRECT:
Always ensure graph defaults include a root `Output Pose`, seed/connect a `StateGraphNode` when legacy machine data exists, and keep first-node state machine data synchronized with legacy fallback fields during migration/load/save paths.

RULE:
Graph-backed animator evaluation and persistence must keep root output-link validity and legacy state-machine parity, so older payload paths remain stable while NodeGraph ownership becomes authoritative.

---


### Scene/Animation - Nested State Graph Runtime Ownership Contract

### Scene/Animation - Transition Crossfade Easing Contract

❌ WRONG:
Driving state-transition crossfades and authored manual blend-tree weights through the same always-linear alpha path, which makes transitions feel harsh and tempts fixes that accidentally distort 1D/2D blend-tree sampling.

✅ CORRECT:
Keep manual blend-tree alpha authored and linear, but ease transition-driven crossfade alpha separately so clip transitions get a smoother ramp without changing blend-tree parameter behavior.

RULE:
Animation transition smoothing must be scoped to transition crossfades only; do not change authored blend-tree alpha semantics when softening transitions.

---


### Scene/Animation - Blend1D Fade Duration Ownership Contract

❌ WRONG:
Adding Blend1D fade controls only in UI or only in authored data while still writing the evaluated alpha straight into `AnimationPlayerComponent::blendTime` every frame, which bypasses the manual-blend smoothing seam and makes saved Blend1D fade settings have no runtime effect.

✅ CORRECT:
Store Blend1D fade duration as authored blend-tree data, persist it through `.ganimator` and scene serialization, and drive runtime smoothing by updating `manualBlendTargetAlpha` plus `manualBlendFadeDuration` while leaving `AnimationSystem` responsible for moving the current blend alpha over time.

RULE:
Blend1D feel controls must be authored-data driven and routed through the existing manual-blend target smoothing path; do not reintroduce direct per-frame alpha snaps in `AnimatorSystem`.

---


### Scene/Animation - Transition Target Time Handoff Contract

❌ WRONG:
Sampling a transition target clip on the shared base playback clock and then forcing the adopted clip back to `0.0f` when the crossfade finishes, which makes transitions appear to blend correctly at first and then visibly restart from key 0 at handoff.

✅ CORRECT:
Track a separate target clip playback time for non-manual transitions, advance it while the crossfade is active, and transfer that target time to the primary playback clock when the target clip takes ownership.

RULE:
Transition crossfades must preserve target clip playback progress across handoff; do not share one playback clock between source and target clips and then reset the adopted target to frame 0.

---


### Editor/Terrain/Foliage - Viewport Mouse Ownership Contract

WRONG:
Allowing terrain/foliage brush stroke begin or drag-apply paths to run when the viewport does not own mouse input (for example while interacting with floating editor windows over the viewport), including bypassing ownership checks for already-active strokes.

CORRECT:
Gate both stroke start and stroke application behind explicit viewport ownership (`viewportHovered && viewportFocused`) so brush mutations execute only when the scene viewport owns pointer interaction.

RULE:
Terrain and foliage brush tools must never mutate scene data unless the scene viewport owns mouse input for that frame.

---


### Scene/Editor - Foliage Brush Spatial Query + Dirty-Type Batch Contract

WRONG:
Running spacing checks, erase brush filtering, and paint-triggered batch regeneration by scanning all foliage instances and rebuilding all batches whenever any foliage stroke mutates one type.

CORRECT:
Maintain compact foliage instance arrays plus a spatial cell index and per-type index map so brush queries operate on nearby candidates only, and mark only affected foliage type/cell data dirty. Rebuild foliage batches by dirty type unless full rebuild is explicitly required.

RULE:
Foliage paint/erase updates must be cell-local and type-local by default: avoid global O(n) scans and avoid full-batch rebuilds for single-type edits.

---


### Scene/Animation - Root Pose Source And Graph-Authored State Editing Contract

❌ WRONG:
Letting `AnimatorSystem` fall through to the empty legacy `animator.stateMachine` when the main graph `Output Pose` is connected directly to a pose-source node, or continuing to have legacy blend-tree panels write only to `AnimatorState::blendTree` after states started owning motion graphs.

✅ CORRECT:
Treat a root graph-connected pose-source node as authoritative final output before considering legacy state-machine fallbacks, and route graph-authored state clip/blend-tree editing into the owned motion graph pose-source node while keeping the legacy fallback blend tree synchronized.

RULE:
Root graph output selection and editor writeback must respect graph-owned pose sources; otherwise animation playback can clear to no clip and clip-editing UI can appear to do nothing.

---


### Scene/Animation - Graph Pose Source Binding And Authoring Surface Contract

❌ WRONG:
Allowing the Animation System panel to create root or motion-graph pose-source nodes without exposing their direct-clip authoring fields, while skeletal binding only gathers referenced animation assets from legacy state-machine blend trees.

✅ CORRECT:
Expose direct-clip editing on selected graph-authored pose nodes in the Animation System panel, and include graph-owned `PoseSourceNode` blend trees when collecting referenced animation assets for the clip library.

RULE:
If graph-authored pose nodes can own motion data, both the authoring UI and clip-binding collectors must treat them as first-class motion sources.

---


### Scene/Animation - Root Graph Binding Parity Contract

❌ WRONG:
Letting runtime resolve the root state machine from the graph-connected `StateGraphNode` while editor/runtime clip-binding still resolves only legacy `animator.graph` / `animator.stateMachine` paths, or returning early before collecting graph-owned pose-source asset references.

✅ CORRECT:
Use the same root graph ownership contract in binding that runtime uses: resolve a connected root `StateGraphNode` first, treat a connected root pose-source as “no state machine”, and still collect graph-owned `PoseSourceNode` asset references regardless of whether a root state machine exists.

RULE:
Root graph evaluation and clip-library binding must resolve the same authoritative graph path; otherwise graph-backed roots can evaluate at runtime with an empty clip library and appear to stop playback.

---


### Scene/Animation - Standalone Motion Reference Stability Contract

❌ WRONG:
Authoring animator direct clips and blend-tree points only as transient indices into whichever clip library happened to be bound that frame, which prevents multi-asset character blending and makes standalone action assets unusable outside a single source library.

✅ CORRECT:
Persist optional animation-asset references per direct clip and blend-tree point, rebuild the per-entity clip library from compatible standalone animation assets before animator evaluation, and resolve authored asset-local clip slots into runtime indices only as a late binding step.

RULE:
Standalone animation blending must be authored with stable asset-backed motion references; transient clip-library indices are legacy fallback only.

---


### Scene/Animation - Pre-Simulation Source Binding Contract

❌ WRONG:
Resolving `AnimationPlayerComponent` clip sources and `SkeletalMeshComponent` skeleton pointers only in late render submission paths, after animator/animation systems already updated for the frame.

✅ CORRECT:
Refresh skeletal animation bindings before simulation (edit-mode animation updates and play-mode fixed ticks) so selected animation assets are available during sampling.

RULE:
Animation source/skeleton binding must execute before animator/animation system updates; render-time binding alone is not sufficient.

---


### Scene/Animation - Standalone Skeleton Asset Ownership Contract

❌ WRONG:
Treating the mesh asset or standalone animation asset that happened to provide embedded skeleton bytes as the authoritative skeleton identity, while editor/runtime maintain separate binding code paths and late render submission can overwrite the correct pre-simulation state.

✅ CORRECT:
Emit/register a standalone `Skeleton` asset for imported skeletal content, persist that skeleton asset as the descriptor dependency for imported mesh/animation artifacts, and resolve `SkeletalMeshComponent` / `AnimationClip::skeletonAssetId` from that dependency through one shared pre-simulation binding path used by both editor and standalone runtime.

RULE:
Imported skeletal ownership must resolve from the standalone skeleton asset dependency, and skeletal binding logic must live in the shared pre-simulation path instead of editor/runtime-specific render-time rebinding.

---


### Scene/Animation - Shared Binder Runtime Path Resolution Contract

❌ WRONG:
Moving skeletal mesh/animation binding into shared Scene code but registering/loading descriptor `runtimePath` values verbatim, even though `AssetDescriptor::runtimePath` is project-relative and the old editor/runtime load paths resolved it through the project root first.

✅ CORRECT:
When the shared skeletal binder registers or requests mesh/animation/skeleton runtime binaries, resolve relative `runtimePath` values against the current project root before calling `AssetRegistry::RegisterAsset(...)` or `AssetLoader::RequestLoad(...)`.

RULE:
Shared Scene asset-backed binding must preserve project-root runtime-path resolution parity with `AssetManager`; otherwise clips and skeletons can silently fail to load when the process cwd is not the project root.

---


### Asset Registry - Imported Runtime Tag Consistency Contract

❌ WRONG:
Letting the shared skeletal binder and the editor/runtime render path register the same imported `.gena` runtime path under different asset tag types, which makes `AssetRegistry::RegisterAsset(...)` return a type mismatch for the second caller and silently breaks mesh resolution.

✅ CORRECT:
All systems that touch the same imported `.gena` runtime path must use the same shared registry tag type.

RULE:
Imported runtime `.gena` assets must have one shared `AssetRegistry` tag identity across binding, rendering, and any other binary-data consumers.

---


### Scene/Animation - Standalone Helper-Bone Remap Contract

❌ WRONG:
Rejecting standalone animation assets solely because Assimp FBX helper nodes (`_$AssimpFbx$_PreRotation`, `_$AssimpFbx$_Scaling`, etc.) expanded the imported animation skeleton layout compared with the mesh skeleton layout, even though the real authored bones still match.

✅ CORRECT:
Keep the mesh skeleton authoritative for skinning and, when standalone animation skeletons differ only by helper-node expansion, remap clip tracks onto the mesh skeleton by canonical bone name with helper tracks filling missing transform components. Missing target bones must fall back to bind pose rather than rejecting the whole standalone clip source.

RULE:
Standalone animation binding must tolerate Assimp FBX helper-bone expansion and partial track coverage when the authored hierarchy matches after canonicalization.

---


### Asset Pipeline - Animation Action Export Granularity Contract

❌ WRONG:
Exporting imported mesh animations only as one aggregated standalone animation artifact, which prevents per-action clip selection workflows expected by modern animation authoring.

✅ CORRECT:
Export standalone animation outputs at clip/action granularity (one Animation asset per imported action) with deterministic sanitized filenames and collision-safe suffixing, while retaining aggregate exports needed for backward compatibility.

RULE:
Mesh animation import must emit per-action Animation assets and preserve compatibility outputs.

---


### Scene/Animation - Skinned Bind-Pose Fallback Contract

❌ WRONG:
Treating skinned entities with no active clip as having no valid pose, which suppresses bind-pose skinning/debug output and hides skeleton overlays for authored skeletons that currently have no assigned animation.

✅ CORRECT:
When a valid skeleton exists but no clip is assigned, build the bind pose through the normal local -> global -> final palette path and keep the skeletal pose valid for rendering/debug inspection.

RULE:
Absence of an active clip is a bind-pose fallback case, not an invalid-pose case.

---


### Scene/Animation - AnimationPlayer Removal Bind-Pose Contract

❌ WRONG:
Removing `AnimationPlayerComponent` from an entity with skeletal data without rebuilding the pose palette, leaving the last sampled animation matrices latched in `SkeletalPoseComponent`.

✅ CORRECT:
When `AnimationPlayerComponent` is removed and a valid skeletal mesh/skeleton still exists, immediately rebuild bind-pose local/global/final matrices into `SkeletalPoseComponent` and keep `poseValid=true`.

RULE:
Animation player removal must restore bind pose immediately for the same frame.

---


### Scene/Animation - Mesh Skeleton Ownership Contract

❌ WRONG:
When selecting standalone animation assets, replacing `SkeletalMeshComponent::skeleton` with the animation source skeleton, which changes bind-pose ownership and can break mesh skinning.

✅ CORRECT:
Keep the mesh skeleton authoritative for skinning. Standalone animation assets may override clip source only when skeleton layouts are compatible.

RULE:
Standalone animation clip assignment must never transfer skeleton/bind-pose ownership away from the rendered mesh asset.

---


### Runtime/Scene - Startup Scene Animation Component Coverage Contract

❌ WRONG:
Loading startup scenes through `ModuleManager::LoadStartupSceneToRegistry(...)` while copying only transform/render-light components and omitting skeletal animation components, which silently strips animation authoring state from loaded entities.

✅ CORRECT:
When startup scenes are loaded into the runtime registry, preserve component coverage parity for animation entities by mapping/copying `SkeletalMeshComponent`, `SkeletalPoseComponent`, `AnimationPlayerComponent`, and `AnimatorComponent`.

RULE:
Startup scene registry-copy paths must keep animation component coverage in sync with scene serializer output.

---


### Asset Pipeline - Generated `.gena` Type Classification Contract

❌ WRONG:
Registering generated `.gena` files using extension-only assumptions (for example defaulting all `.gena` artifacts to `Texture`), which hides real asset kinds such as standalone animation outputs.

✅ CORRECT:
Read and validate `.gena` headers (`magic/version/type`) before registration and map descriptors from the encoded type.

RULE:
Generated `.gena` artifacts must be typed from file headers, not guessed from extension.

---


### Asset Pipeline - Animation-Only Scene Import Contract

❌ WRONG:
Rejecting Assimp source scenes before skeletal export just because they contain no triangle geometry, even when the scene has a compatible skeleton hierarchy and animation clips.

✅ CORRECT:
Allow animation-only source scenes to import through the same pipeline, emit a primary Animation `.gena` output, emit per-action animation assets, and persist descriptor type from the generated file header.

RULE:
Animation-only source scenes are valid import inputs when skeletal hierarchy + clips can be extracted; geometry is not required for standalone animation assets.

---


### Asset Pipeline - Standalone Animation Import Scale Parity Contract

❌ WRONG:
Routing `GenaAssetType::Animation` imports through the GenesisImporter mesh backend while only the Mesh branch forwards stored `meshSettings` flags, leaving standalone animation imports stuck at default scale `1.0` even when the asset descriptor or import UI specifies another scale.

✅ CORRECT:
Any asset type that uses the mesh import backend must reuse the same stored mesh import settings and command-line flags, especially `mesh.scaleFactor`, so standalone animation skeleton/clip data stays in the same translation/scale space as the matching skeletal mesh.

RULE:
If `AssetImporter` sends an asset through the mesh importer path, that path must load and forward `MeshImportSettings` regardless of whether the requested asset type is Mesh or Animation.

---


### Scene/Animation - Helper-Chain Rotation Collapse Contract

❌ WRONG:
Collapsing standalone animation helper-node layouts onto the mesh skeleton by choosing one preferred translation/rotation/scale track per canonical bone component. That works for sparse helper scale data, but it drops FBX `_$AssimpFbx$_PreRotation` offsets because the final target-bone local transform is the composition of the helper chain, not any one track in isolation.

✅ CORRECT:
When standalone animation remap collapses same-canonical helper chains onto the authoritative mesh skeleton, sample every helper/local bone in that chain against the source skeleton bind defaults, compose the local matrices in hierarchy order, and decompose the composed result back into the target bone track. Keep component-priority copying only as a failure fallback.

RULE:
Helper-node remap for standalone animation assets must compose same-canonical local transforms in hierarchy order; do not treat FBX pre-rotation/scaling helpers as interchangeable single-component track sources.

---


### Scene/Animation - Root Bind Basis Rebase Contract

❌ WRONG:
Treating standalone animation skeletons as compatible with the mesh skeleton purely because bone names and parent indices line up, then copying sampled source local poses directly into remapped target tracks. If the two skeletons distribute the same top-level basis rotation across different root bones, the whole character inherits the wrong tilt even though the hierarchy names still match.

Also wrong: rebasing every remapped descendant bone into the target bind basis once the root mismatch is detected. In the verified OOT case, only the top root chain redistributed the basis; descendants already lived in the correct local animation space relative to that chain.

✅ CORRECT:
When remapping standalone animation clips onto the authoritative mesh skeleton, rebase sampled source locals from the source bind basis onto the target bind basis only on the top root chain where the bind-basis distribution actually differs. For collapsed helper/root chains, compute the collapsed source bind local, then apply `targetBind * inverse(sourceBind) * sampledSourceLocal` before decomposing back to TRS.

RULE:
Standalone animation remap must preserve bind-basis ownership from the target mesh skeleton, but rebase only the root-chain bones that actually carry the bind-basis mismatch. Matching bone names/parents is not sufficient when source and target root bind locals differ, and rebasing the whole descendant hierarchy will overcorrect valid local animation data.

---


### Scene/Animation - Animation Source Asset Persistence Contract

❌ WRONG:
Allowing Animation Player to select standalone animation assets at runtime/editor UI without serializing the selected source, causing clip source to reset after scene reload.

✅ CORRECT:
Persist `AnimationPlayerComponent` animation source asset IDs with explicit scene-version gating and backward-compatible suffix parsing.

RULE:
Any new animation clip-source reference exposed in editor authoring must be scene-serialized with version-safe load fallbacks.

---


### Asset Pipeline - Import Settings Ownership Contract

❌ WRONG:
Collecting import settings in editor UI/sidecars but overriding them in `AssetImporter::RunImporter` with hard-coded defaults (for example forcing texture/material extraction), causing import behavior to diverge from authored settings.

✅ CORRECT:
Treat persisted/requested import settings as the authoritative source of importer CLI flags; forward explicit enable/disable switches so runtime behavior matches authored intent.

RULE:
Asset importer command construction must never silently override user-authored mesh import settings.

---


### Editor/Asset Browser - Import Entry Point Consistency Contract

❌ WRONG:
Maintaining a separate Asset Browser import path that performs direct file copy + immediate reimport, bypassing editor import options/panel flow.

✅ CORRECT:
Route Asset Browser import initiation through the same `EditorApp::ImportAssetsToDirectory` workflow used by top-level import actions so importer options and settings UI always appear consistently.

RULE:
All editor "Import Assets..." entry points must use one shared import workflow that opens importer options before execution.

---


### Editor/UI - Native Dialog Buffer Stack Budget Contract

❌ WRONG:
Allocating very large temporary file/filter buffers on stack in frequently-called UI paths (for example import context menus), or returning large fixed arrays by value, which can trigger stack probes/overflows in deep call stacks.

✅ CORRECT:
Use heap-backed buffers (`std::vector<char>`) or in-place fill APIs for large native dialog buffers, and avoid returning large arrays by value.

RULE:
Editor native file-dialog code must keep large mutable buffers off the stack.

---


### Editor/UI - Native Dialog Helper Parity Contract

❌ WRONG:
Fixing stack-heavy native dialog buffers in one editor module while keeping duplicate helper implementations elsewhere (for example `EditorApp`) that still return/allocate large fixed arrays.

✅ CORRECT:
When a native dialog safety fix is applied, audit all call paths and helper duplicates to enforce the same buffer strategy everywhere.

RULE:
Native dialog helper behavior and stack-safety constraints must be consistent across all editor entry points.

---


### Editor/Scene - Clone World Component Coverage Contract

❌ WRONG:
Adding new scene components (for example `AnimatorComponent`) but forgetting to update editor clone helpers (`CopyRegistryToRegistry`, `CopyEntitySubtreeToRegistry`), which drops components during save/play/prefab clone flows before serialization.

✅ CORRECT:
Whenever a serializable component is introduced or expanded, update all editor/world clone helpers to copy it, and sanitize runtime-only fields while cloning.

RULE:
Scene save/play/prefab clone paths must preserve component coverage parity with serializer expectations.

---


### Scene/Animation - Animator Controller Asset Reference Persistence Contract

❌ WRONG:
Adding animator controller asset references in runtime data but not serializing them with explicit version-gated suffix parsing, causing references to disappear after scene reloads or breaking later suffix-token parsing order.

✅ CORRECT:
Persist controller references via a dedicated animator suffix token (`AR`) with explicit scene-version gate and cursor advancement before parsing subsequent suffix blocks (`GT`, `AB`, etc.).

RULE:
Any new animator suffix payload must be version-gated, cursor-advancing, and backward compatible with prior scene versions.

---


### Scene/Animation - 2D Blend Tree Sampling Fidelity Contract

❌ WRONG:
Selecting only nearest two 2D blend points at runtime, which causes abrupt sample changes in sparse/irregular point layouts and ignores wider authored point influence.

✅ CORRECT:
Accumulate weighted influence from all 2D points (with stable per-clip aggregation) and collapse to dominant clip pair for current dual-clip runtime output.

RULE:
2D blend-tree runtime evaluation must use multi-sample point weighting with deterministic aggregation; nearest-two-only point selection is not acceptable.

---


### Scene/Animation - Layer Sample Lifetime + Mask Composition Contract

❌ WRONG:
Compiling animator layers but not refreshing/clearing `AnimationPlayerComponent.layerSamples` on graph changes or early-return paths, leaving stale clip pointers/masks that bleed incorrect poses into unrelated states.

✅ CORRECT:
Treat layer samples as per-frame runtime output: regenerate from compiled layers after animator evaluation and clear them whenever animator state is invalid/uninitialized; apply masks deterministically per bone for additive/override composition.

RULE:
Animator layer samples must be rebuilt-or-cleared every update and must never outlive the compiled layer cache they reference.

---


### Gameplay/Animation - Animator Enter/Exit Notify Determinism Contract

❌ WRONG:
Emitting animator enter/exit notifies directly from transient transition branches without persistent per-entity tracking, which causes duplicate enters, missed exits on entity removal, or no initial enter on play start.

✅ CORRECT:
Bridge animator notifies through a fixed-tick gameplay subsystem that tracks last observed valid state per entity, emits `Exit(old)` then `Enter(new)` on change, emits one initial enter when first valid, and emits exit when animator becomes invalid/removed.

RULE:
Animator state enter/exit events must be produced by deterministic per-entity state-diff tracking with lifecycle cleanup.

---


### Scene/Animation - Compiled Graph Cache Invalidation Contract

❌ WRONG:
Compiling animator runtime state/transition data once and reusing it after authored graph edits (state/transition/condition/blend-tree changes), causing runtime evaluation to use stale compiled rules.

✅ CORRECT:
Track a deterministic authored-graph layout hash and rebuild compiled runtime graph cache before evaluation whenever layout changes.

RULE:
Animator compiled-graph caches must be layout-invalidated before use; stale compiled transitions/states are not allowed.

---


### Scene/Animation - Parameter Lookup Cache Invalidation Contract

❌ WRONG:
Caching animator parameter name lookups but never invalidating cache entries when parameter list/name/type changes, causing conditions/blend trees to resolve stale indices.

✅ CORRECT:
Track a deterministic parameter-layout hash and rebuild runtime lookup cache whenever layout changes before evaluating transitions/blend trees.

RULE:
Any runtime parameter-name cache must be layout-invalidated before use; stale cached indices are not allowed.

---


### Scene/Animation - Transition Interruption Ownership Contract

❌ WRONG:
Authoring `canInterrupt` on animator transitions but never honoring it in runtime transition evaluation, so crossfades cannot be interrupted and authored interruption behavior is silently ignored.

✅ CORRECT:
During active transitions, evaluate only interruption-authorized transitions and keep deterministic transition selection priority (current-state transitions before Any-State transitions).

RULE:
Animator transition runtime must enforce authored interruption semantics and deterministic priority ordering to match state-machine authoring intent.

---


### Scene/Serialization - Optional Suffix Token Cursor Ownership Contract

❌ WRONG:
Parsing optional serialized suffix tokens (for example animator `AG`) but leaving the suffix cursor at the old position, so later token parsing (`GT`, `AB`, etc.) reads stale bytes and drops data.

✅ CORRECT:
When an optional token parse succeeds, advance the shared suffix cursor by consumed character count and continue parsing remaining suffix tokens from the new cursor position.

RULE:
Scene serializer suffix parsers must consume tokens in-order on one advancing cursor to preserve backward compatibility and data round-trips.

---


### Editor/UI - ImGui Dynamic Label ID Stability Contract

❌ WRONG:
Using mutable display text (for example state/parameter names) directly as ImGui tree node IDs while the same data is being edited, causing focus loss after each typed character.

✅ CORRECT:
Use stable hidden IDs (`##StableId`) for tree nodes/widgets and keep mutable text only for display.

RULE:
Any editor rename workflow must use stable ImGui IDs independent of the value being typed.

---


### Editor/UI - NODISCARD Helper Return Consumption Contract

❌ WRONG:
Marking local panel helper functions as `[[nodiscard]]` and then calling them for side effects while silently discarding return values, producing repeated C4834 warnings in editor builds.

✅ CORRECT:
When ignoring a `[[nodiscard]]` helper result intentionally, make the intent explicit with `static_cast<void>(helperCall(...))`, or consume the returned value.

RULE:
Editor panel helper calls must not introduce avoidable `[[nodiscard]]` build warnings; intentional discards must be explicit.

---


### Editor/UI - Animator Graph Canvas Coordinate Ownership Contract

❌ WRONG:
Mixing screen-space and graph-space values when implementing pan/zoom/draggable nodes, which causes hitbox drift, edge misalignment, and inconsistent transition target selection at non-1.0 zoom.

✅ CORRECT:
Keep authored node positions in graph space, apply one deterministic graph->screen transform for draw/input, and convert drag/wheel interactions through inverse screen->graph mapping.

RULE:
Interactive node editors must maintain a single authoritative coordinate space with explicit forward/inverse transforms before adding authoring interactions.

---


### Scene/Animation - Blend Tree Manual-Alpha Ownership Contract

❌ WRONG:
Driving continuous blend-tree weights through `AnimationPlayerComponent` while leaving clip-crossfade auto-advance enabled, causing weights to drift and eventually collapse to one clip.

✅ CORRECT:
When blend trees author per-frame blend alpha, keep `AnimationSystem` in explicit manual-blend mode for that player so blending uses supplied alpha without auto-advancing/committing clips.

RULE:
Blend-tree-controlled clip pairs must use explicit manual alpha ownership; automatic crossfade progression is only for transition blends.

---


### Editor/Inspector - SubMesh Material Mapping + Bounds Parse Budget Contract

❌ WRONG:
Using selected submesh ordinal as inspector material slot index, and reparsing full mesh metadata every frame for selected-submesh gizmo bounds.

✅ CORRECT:
Resolve selected submesh material slot from mesh metadata (`GenaMeshSubMesh.materialIndex`) and cache parsed submesh bounds/metadata per mesh asset revision.

RULE:
Submesh-aware editor workflows must use explicit submesh->material mapping and avoid per-frame mesh file/byte parsing in steady-state UI/gizmo paths.

---


### Renderer/UI - ImGui Descriptor Pool vs Preview Burst Capacity Contract

❌ WRONG:
Keeping ImGui Vulkan descriptor pool limits (especially `maxSets` and `COMBINED_IMAGE_SAMPLER` count) below peak editor thumbnail/material preview demand, then continuing texture registration when cache growth is unbounded.

✅ CORRECT:
Size ImGui descriptor pool capacity comfortably above peak preview registration demand, and enforce thumbnail cache ceilings so browsing very dense imported folders cannot exhaust descriptors.

RULE:
Any editor feature that registers runtime preview/icon textures must validate ImGui descriptor pool capacity and apply bounded cache growth.

---


### Editor/UI - Asset Browser Preview Caching and View Parity

❌ WRONG:
Adding thumbnail/preview rendering only in one Asset Browser mode (grid or list), or regenerating preview textures every frame while entries are visible.

✅ CORRECT:
Route both grid and list entries through one shared preview-resolution path, cache preview textures by stable `AssetID`/path key, and invalidate caches only on refresh/import/mutation events.

RULE:
Asset Browser visual previews must keep grid/list parity and avoid per-frame preview texture generation.

---


### Editor/UI - Material Source (.gmat) Default Preview Fallback Contract

❌ WRONG:
Leaving `.gmat` source entries without a resolved material preview on generic file icon fallback.

✅ CORRECT:
When a `.gmat` source entry has no resolved material-asset preview, show a deterministic default material preview thumbnail (default material values) so material files remain visually identifiable as materials.

RULE:
`.gmat` entries should render a material-style preview even without a resolved material asset ID.

---


### Editor/UI - Thumbnail/Icon Color Space Contract

❌ WRONG:
Uploading editor UI thumbnails/icons with SRGB runtime texture format while displaying them through a non-SRGB UI presentation path, causing thumbnails/icons/previews to appear too dark.

✅ CORRECT:
Use UNORM upload for editor UI icon/thumbnail textures, and gamma-encode generated linear preview colors before byte packing.

RULE:
Editor UI texture uploads must preserve expected display brightness by matching upload format and preview pixel encoding to the UI presentation path.

---


### Editor/UI - Asset Browser Icon Filename + Texture Thumbnail Fallback Contract

❌ WRONG:
Hardcoding only one icon filename per asset kind (when the project icon pack uses different names), and relying exclusively on runtime texture-slot resolution for thumbnail display.

✅ CORRECT:
Try deterministic icon filename candidates per icon kind, then fallback procedurally; for texture thumbnails, keep runtime-slot resolution first and fallback to source-image decode/upload when runtime resolution is unavailable.

RULE:
Asset Browser icon/thumbnail rendering must tolerate icon-pack filename variants and must have a source-image thumbnail fallback path.

---


### Editor/UI - Material Preview Input Parity Contract

❌ WRONG:
Rendering material preview spheres from scalar color/spec values only while ignoring authored albedo/normal inputs.

✅ CORRECT:
Apply material albedo texture/color, roughness scalar, and normal-map perturbation in preview shading (with material UV transform/addressing) so the preview tracks authored material inputs.

RULE:
Material preview rendering must reflect authored albedo/roughness/normal inputs, not scalar-only approximations.

---


### Editor/UI - Asset Browser vs Viewport Icon Source Ownership Contract

❌ WRONG:
Keeping Asset Browser fallback icons locked to Font Awesome when the project explicitly provides imported browser icon textures (`folder`, `file`, `script`, `mesh`) in `assets/icons`.

✅ CORRECT:
Use project icon textures from `assets/icons` for Asset Browser fallback visuals when available, and keep Font Awesome only as a fallback path when icon textures are missing.

RULE:
Asset Browser fallback should prefer project `assets/icons` textures for folder/file/script/mesh; keep glyph fallback for resilience.

---


### Editor/UI - Viewport Gizmo Icon Overlay Mapping Contract

❌ WRONG:
Projecting world gizmo icons against full panel bounds or main-window coordinates instead of the rendered viewport image rectangle, causing drift/misalignment when viewport scaling mode introduces letterboxing/pillarboxing.

✅ CORRECT:
Project world gizmo icons into the same image-space rectangle used by viewport rendering/input (`EditorState.viewportScreenX/Y/Width/Height`), clip icon draw calls to that image rect, and keep icon size constant in screen pixels.

RULE:
Viewport gizmo icon overlays must use viewport image-space coordinates and clip rects, never raw panel bounds.

---


### Editor/UI - Viewport Overlay Vulkan Y-Flip Projection Contract

❌ WRONG:
Projecting world overlay points for ImGui draw-lists with the renderer's Vulkan Y-flipped projection matrix without compensating the flip, causing icons/overlays to drift relative to entities when moving the camera.

✅ CORRECT:
When converting world points to ImGui viewport image-space, compensate Vulkan projection Y-flip exactly once (for example via `ndcY = -ndc.y` or by unflipping projection before `viewProj` composition), matching ImGuizmo overlay behavior.

RULE:
Any ImGui/ImGuizmo world overlay projection using renderer camera matrices must apply Vulkan Y-flip compensation exactly once before screen mapping.

---


### Editor/UI - Viewport Icon Click Consumption Order Contract

❌ WRONG:
Running generic viewport pointer-drag / renderer-pick selection first and handling world-icon clicks afterward, which causes icon clicks to be overridden by scene picking.

✅ CORRECT:
Run world-icon hit testing in viewport image-space before beginning pointer drag, and consume left-click selection when an icon is clicked so generic pick flow is skipped for that click.

RULE:
Clickable viewport overlays must consume input before fallback scene-pick/drag logic in the same frame.

---


### Editor/UI - Icon Font Merge and Reuse Contract

❌ WRONG:
Hardcoding icon glyph literals across panels, or using icon strings without merging the icon font into the ImGui atlas first.

✅ CORRECT:
Keep icon glyphs centralized in a shared header, merge Font Awesome into the base ImGui font during renderer ImGui initialization, and use shared icon helpers/macros in hierarchy/inspector/toolbar UI.

RULE:
Font-based editor icons must be atlas-merged at startup and referenced through shared icon definitions, never ad-hoc literals.

---


### Editor/UI - Icon-Only Control Discoverability Contract

❌ WRONG:
Switching high-frequency controls to icon-only buttons without preserving affordance/discoverability, making intent ambiguous.

✅ CORRECT:
When using icon-only controls (for example play/pause/step), provide clear hover tooltips and keep icon mapping centralized in shared icon definitions.

RULE:
Icon-only editor controls must remain self-explanatory via tooltip affordances and shared icon semantics.

---


### Physics/Gameplay - Controller Debug Trace Lifecycle Contract

❌ WRONG:
Leaving temporary high-frequency character-controller rotation diagnostics enabled after the fix is validated, or keeping debug-only state that no longer serves runtime behavior.

✅ CORRECT:
Remove temporary controller-facing/yaw traces and any log-only tracking state once the issue is confirmed resolved.

RULE:
High-frequency gameplay debug instrumentation is temporary; once validation is complete, remove the logs and their dedicated bookkeeping.

---


### Physics/Gameplay - Orbit Input Direction and Debug Trace Lifecycle Contract

❌ WRONG:
Keeping temporary high-frequency orbit debug traces enabled after validation, or silently changing camera input direction without a single explicit integration sign convention.

✅ CORRECT:
Remove temporary orbit rotation traces once the bug is verified fixed, and keep orbit yaw/pitch integration direction explicit and intentional in one place.

RULE:
Orbit camera input direction must be deliberate and centralized; debug trace instrumentation is temporary and must be removed when no longer needed.

---


### Physics/Gameplay - Same-Tick Hierarchy Pose Source Contract

❌ WRONG:
Reading `TransformComponent::worldMatrix` in a gameplay subsystem after another subsystem changed local transforms earlier in the same fixed tick, assuming world matrices are already refreshed.

✅ CORRECT:
For same-tick world pose needs, resolve world pose from current local transform hierarchy chain (or refresh transforms before read), so subsystem math does not consume stale parent/world orientation.

RULE:
Gameplay subsystems that depend on same-tick world pose after local transform writes must not rely on stale pre-subsystem `worldMatrix` snapshots.

---


### Editor/Viewport - MMB Pan and Framed Focus Contract

❌ WRONG:
Keeping editor pan hidden behind `Alt + MMB`, letting framed focus use the wrong pitch sign, reusing orbit-position yaw/pitch as fly-look yaw/pitch after focus, or recomputing a new focus pose on the last transition frame instead of preserving the interpolated target pose, which makes viewport navigation feel inconsistent and can place the camera below the target or make the final focus frame flip away from the intended view.

✅ CORRECT:
Treat `MMB` drag as direct viewport-plane pan in editor navigation, scale pan from the active look sensitivity, keep orbit rotation on modified input, drive `F` focus from the selected entity's world bounds through the editor-camera seam with a short eased transition and an above-target framing pitch, keep separate sync paths for orbit-position angles versus fly-look angles so post-focus RMB rotation starts from the live camera pose, and finish the transition from the already interpolated target pose instead of rebuilding it again on the last frame. In fly navigation, use the mouse wheel for forward/back dolly zoom instead of unrelated speed changes.

RULE:
Editor viewport navigation must expose direct middle-mouse pan, keep pan/zoom scaling aligned with the active camera sensitivity model, and make selection focus frame actual bounds from a stable above-target pose without mixing orbit-position state with fly-look state or recomputing a different pose at transition completion.

---


### Physics/Gameplay - Fixed-Substep Mouse Sample Integration Contract

❌ WRONG:
Gating camera-look smoothing/integration on frame-level mouse deltas that can be observed repeatedly by multiple fixed substeps, allowing one input sample to be integrated multiple times.

✅ CORRECT:
Gate look integration on per-sample mouse movement (delta against last consumed cursor sample), and clear smoothing state when no new sample exists so fixed-step catch-up cannot re-apply stale look input.

RULE:
Play-camera yaw/pitch must consume each mouse sample at most once regardless of fixed-step substep count.

---


### Physics/Gameplay - Third-Person Camera Yaw Authority During Capture-Off Frames

❌ WRONG:
Returning early from attached play-camera yaw maintenance when mouse-look capture is disabled, or reconstructing orbit yaw from transform offsets at begin play, which allows character transform rotation to leak back into camera yaw authority.

✅ CORRECT:
Maintain persistent camera world-yaw/local-yaw compensation and movement basis updates even on capture-off frames, and keep `OrbitCameraComponent` authored `yaw/pitch` as begin-play source-of-truth instead of deriving from entity transforms.

RULE:
Third-person camera yaw ownership must remain one-way and state-driven at all times: character reads camera yaw basis; camera yaw is never re-derived from character/target transforms.

---


### Scene/Runtime - Entity Active Hierarchy Contract

❌ WRONG:
Treating inspector `Active` as a proxy for unrelated component fields (`MeshComponent.visible`, `CameraComponent.isActive`) or evaluating active state as entity-local only while ignoring parent-chain disable state

✅ CORRECT:
Use a dedicated scene `ActiveComponent` for entity-level activation authoring, evaluate effective activity through hierarchy-aware checks, and gate runtime/editor/physics/query iteration on effective active state

RULE:
Entity active state must be component-authored and hierarchy-aware; systems must not infer global active behavior from per-component visibility toggles

---


### Physics/Queries - Layer Ownership vs Interaction Mask Contract

❌ WRONG:
Treating collider filtering as a single shared mask (`A.mask & B.mask`) or querying against collider interaction masks instead of collider owned layer bits

✅ CORRECT:
Store one owned layer bit per collider plus an interaction mask, gate collision pairs with two-way checks (`A.mask` contains `B.layer` and `B.mask` contains `A.layer`), and gate query masks against collider owned layer bits

RULE:
Collision/query filtering must remain layer-owner + interaction-mask based; do not collapse back to symmetric mask-only filtering

---


### Gameplay/Authoring - Tag Name vs Runtime ID Contract

❌ WRONG:
Persisting or editing gameplay tags as opaque hashes/IDs only, forcing authoring/debug paths to manipulate raw numeric values directly

✅ CORRECT:
Define/register gameplay tags by human-readable names, resolve once through a registry to compact numeric IDs, and keep all runtime tag checks/comparisons ID-based

RULE:
Gameplay tag authoring/debug interfaces must show names while ECS/runtime logic stores and compares only numeric tag IDs

---


### Scene/Gameplay - Stable Tag Serialization Contract

❌ WRONG:
Serializing gameplay tags as runtime-local numeric IDs without persisting a stable scene identity mapping

✅ CORRECT:
Serialize gameplay tags using stable names in scene data, then register/resolve those names into runtime numeric IDs during load

RULE:
Gameplay tag scene persistence must use stable name identity; runtime IDs are transient execution details and must not be the sole persisted form

---


### Scene/Serialization - Suffix Token Adjacency Contract

❌ WRONG:
Parsing suffix payloads (for example `COL`, `AN`) by fixed offset from a previous token (`CC`) and assuming they are adjacent in the serialized line

✅ CORRECT:
Resolve optional suffix payloads by explicit token markers (for example `" COL "`, `" AN "`) so newly added optional tokens (such as `OC`) cannot shift parsing and silently drop components

RULE:
Scene line suffix parsing must be marker-based, not adjacency-based; adding a new optional suffix token must not invalidate existing suffix loads

---


### Editor/UI - Hierarchy Rename Naming Contract

❌ WRONG:
Assigning hierarchy rename text directly into `NameComponent` (or only changing display labels) without passing through engine naming helpers

✅ CORRECT:
Commit hierarchy rename through `AssignUniqueEntityName(...)` so empty names, uniqueness, and default fallback behavior stay consistent with inspector/editor naming rules

RULE:
All entity rename entry points (Hierarchy, Inspector, or shortcuts) must use shared entity naming helpers instead of ad-hoc name writes

---


### Editor/UI - Inspector Information Architecture Contract

❌ WRONG:
Hiding high-frequency classification controls behind deep nested trees, or using non-tabbed sectioning that makes `Components` and `Tags and Layers` harder to switch between quickly

✅ CORRECT:
Keep entity-level identity/state controls (`Name`, `Active`) at the inspector top, expose `Components` and `Tags and Layers` as side-by-side tabs, and provide dedicated collapsible sections for `Tag` and `Layers` inside the `Tags and Layers` tab

RULE:
Inspector layout must prioritize identity/state first, use fast tab switching between core sections, and keep `Tag`/`Layers` discoverable through one-level collapsible sections inside `Tags and Layers`

---


### Editor/UI - Viewport Scaling Image-Rect Mapping Contract

❌ WRONG:
Applying letterbox/pillarbox viewport scaling modes while still using full panel content size for picks, drag selection, raycasts, gizmo rects, or overlay projection

✅ CORRECT:
When viewport scaling is not full stretch, anchor all interaction and projection math to the rendered image rectangle and its effective viewport dimensions, not the panel content region

RULE:
Viewport scaling and viewport interaction must share the same image-space rectangle/size contract to keep picking, gizmos, and overlays spatially aligned

---


### Editor/Input - Play Mode Mouse Capture Contract

❌ WRONG:
Allowing gameplay camera systems to consume mouse deltas when play capture is inactive, or letting ImGui panels continue to receive mouse interactions while play capture is active

✅ CORRECT:
Switch play mode to captured relative mouse mode (hidden cursor + unbounded deltas) only while the viewport is focused, apply capture state before gameplay simulation, gate gameplay mouse-look consumption on active capture, release capture when focus is lost, restore normal cursor mode on play exit/shutdown, suppress editor-panel mouse interaction while captured, and handle Escape as a guaranteed play-exit action

RULE:
Play mode camera look must be capture-gated end-to-end: only captured viewport focus may drive gameplay mouse-look, focus loss/play exit must release capture, captured mode must block non-viewport panel mouse interaction, and Esc must always stop play mode

---


### Gameplay/Input - Mouse-Look Smoothing Contract

❌ WRONG:
Applying raw per-frame mouse deltas directly to play-camera yaw/pitch without frame-rate-independent filtering, keeping stale look-delta state across capture disable/enable transitions, or hardcoding orbit look-smoothing tuning in runtime code so designers cannot author/persist per-camera values

✅ CORRECT:
Use frame-rate-independent exponential smoothing for play-camera mouse-look deltas, clear/update smoothing baselines when look capture is disabled so re-entry cannot spike rotation, and source orbit look-smoothing sharpness from `OrbitCameraComponent` with scene serialization support

RULE:
Play-camera mouse-look must be smooth and deterministic across frame rates, capture transitions must not introduce first-frame look jumps, and orbit look-smoothing tuning must be component-authored persistent data rather than hardcoded constants

---


### Gameplay/Camera - Orbit Camera Stability Contract

❌ WRONG:
Updating orbit camera world pose without parent-relative transform conversion, or applying collision/lag directly on local coordinates, causing camera jitter, clipping regressions, and hierarchy-dependent drift

✅ CORRECT:
Compute orbit desired pose in world space from target world transform, resolve collision in world space, smooth world-space camera position, then convert back to local transform relative to parent before marking transform dirty

RULE:
Orbit-camera follow/collision/lag math must be world-space authoritative with explicit parent-local conversion at the final transform write step

---


### Gameplay/Camera - Orbit Fallback Pivot + Render Pose Contract

❌ WRONG:
Moving a single-entity orbit camera owner to the resolved camera world position instead of keeping it at the orbit pivot, or rebuilding play-mode orbit camera view from `TransformComponent::worldMatrix` after gameplay writes already produced the authoritative `CameraComponent` pose. This can surface as the camera rotating around itself and authored orbit distance appearing ineffective even though orbit state is updating.

✅ CORRECT:
Keep the entity that owns `OrbitCameraComponent` at the pivot for every runtime path, including single-entity fallback rigs, and for orbit-controlled play cameras prefer the resolved `CameraComponent` pose during render extraction rather than stale transform world matrices. The orbit owner remains the pivot/root, while the camera pose itself comes from the resolved orbit result.

RULE:
Orbit pivot authority always belongs to the `OrbitCameraComponent` owner, and play-mode render extraction must not override an orbit camera's resolved component pose with lagging transform hierarchy state

---


### Build/CMake - Editor Incremental Dependency Contract

❌ WRONG:
Coupling `GenesisEditor` to the shared `CompileShaders` custom target and leaving editor compilation to repeatedly parse the same heavy common headers without a target-local PCH.

✅ CORRECT:
Keep shader compilation owned by the executable that consumes those runtime shader outputs (`Sandbox` here), and give `GenesisEditor` a minimal editor-only precompiled header for stable high-fanout headers such as ImGui and common STL includes.

RULE:
Incremental editor builds must not depend on unrelated shader targets. Shared build helpers should be attached only to the targets that need them, and heavy stable editor headers should be centralized through a target-local PCH instead of being reparsed in every translation unit.

---


### Build/CMake - Windows Pre-Link Process Stop Contract

❌ WRONG:
Using `taskkill /F /IM <name>.exe` as an unconditional `PRE_LINK` cleanup step, which can turn a no-op incremental relink into a minute-scale stall even when the process is not running.

✅ CORRECT:
Keep the cleanup path behind `WIN32` guards and use a fast native query/stop sequence (`Get-Process` with `Stop-Process`) that returns quickly when the target process is absent.

RULE:
Windows-only pre-link process cleanup must use a fast no-op path. Do not attach broad shell commands that can dominate incremental build time when nothing needs to be terminated.

---


### Gameplay/Camera - Orbit Self-Collision Exclusion Contract

❌ WRONG:
Allowing orbit collision raycasts to treat the followed character/camera rig hierarchy as blocking geometry, which can clamp the camera into the character on play entry

✅ CORRECT:
Ignore raycast hits belonging to orbit root/child camera/target and their transform-attachment hierarchy, and continue resolving until a non-self blocker is found (or no blocker exists)

RULE:
Orbit camera collision must never self-occlude against its own rig or followed-character hierarchy; only external geometry may clamp orbit distance

---


### Gameplay/Camera - Orbit Parent-Child Ownership Contract

❌ WRONG:
Treating the orbit component entity as the camera entity directly while also expecting a separate child camera transform, leading to distance behavior mismatch and hierarchy drift

✅ CORRECT:
Keep orbit/pivot state on parent entity (`OrbitCameraComponent`) and camera rendering state on child entity (`CameraComponent`), with distance controlling child offset from parent orbit pivot

RULE:
Orbit camera hierarchy must be parent pivot + child camera; distance semantics are parent-to-child, not target-to-component-owner

---


### Gameplay/Camera - Orbit Distance Single-Source Contract

❌ WRONG:
Keeping multiple authored orbit distance controls (`distance`, `minDistance`, `maxDistance`) when runtime behavior should be driven by one direct parent-to-child spacing value, causing hidden clamp side effects and inconsistent authoring expectations

✅ CORRECT:
Keep only `distance` in `OrbitCameraComponent`, and have inspector/runtime zoom update that single value directly (with only non-negative sanitization)

RULE:
Orbit camera child spacing must be controlled by one authoritative `distance` scalar in the component; do not reintroduce min/max distance fields

---


### Gameplay/Camera - Orbit Root-Pivot Authority Contract

❌ WRONG:
Deriving orbit pivot from target entity position and effectively applying orbit behavior on the target path instead of the entity that owns `OrbitCameraComponent`

✅ CORRECT:
Use the orbit-component entity transform as the authoritative pivot/root, and compute child-camera offset from that root using `distance` as spring-arm length

RULE:
Orbit runtime must never reassign pivot authority away from the entity that owns `OrbitCameraComponent`

---


### Gameplay/Camera - Orbit Distance Direction Sign Contract

❌ WRONG:
Applying spring-arm distance along the forward arm basis for this transform convention, causing positive `distance` to move the child camera forward instead of backward

✅ CORRECT:
Use the orbit arm basis that places the camera behind the orbit root for positive `distance` (and keep begin-play yaw reconstruction on the same basis)

RULE:
Increasing orbit `distance` must always push the child camera backward relative to the orbit root, never forward

---


### Gameplay/Camera - Orbit Debug Distance Visualization Contract

❌ WRONG:
Drawing orbit debug distance from authored values only (or from the wrong entity pair), producing a line that does not represent the camera distance actually applied at runtime

✅ CORRECT:
Draw orbit debug distance from orbit root pivot to resolved child camera world position so visualization matches effective applied arm length

RULE:
Orbit debug distance overlays must always represent actual root-to-child camera separation in world space

---


### Scene/Serialization - Long Entity Line Suffix Truncation Contract

❌ WRONG:
Serializing entity rows into an undersized fixed buffer so late component suffix tokens (for example `OC`) are silently truncated and lost on save

✅ CORRECT:
Keep scene-line serialization capacity large enough for worst-case entity rows so optional suffix component payloads remain intact

RULE:
Scene save serialization must preserve full suffix token chains (`CC`, `OC`, `COL`, etc.) without truncation

---


### Physics/Gameplay - Play Camera Mouse-Look and Character Facing Ownership Contract

❌ WRONG:
Driving character yaw directly from mouse-look camera yaw (especially on attached cameras), or using non-normalized movement vectors that increase diagonal speed

✅ CORRECT:
Keep persistent camera yaw/pitch look state for camera rotation, derive character movement from camera planar yaw only (ignore pitch), normalize non-zero movement intent, and rotate character smoothly toward movement direction

RULE:
Camera look owns camera orientation; character facing must be movement-intent-driven (smoothed shortest-angle yaw), with camera-relative movement computed on the XZ plane only

---


### Physics/Gameplay - Third-Person Camera Yaw Basis Authority Contract

❌ WRONG:
Returning early from mouse-look/camera-basis updates when mouse delta is near zero, which lets movement fallback to transform/world-matrix-derived camera basis and re-couple to character yaw during movement

✅ CORRECT:
Maintain camera yaw basis and local-yaw parent compensation every tick (including zero-mouse-delta frames), and compute character smoothing yaw from stable local/parent-chain rotation state instead of relying on potentially stale world-matrix orientation

RULE:
Third-person camera-relative movement must keep camera yaw state authoritative continuously; zero mouse input must not change ownership of movement basis or camera-world-yaw preservation

---


### Physics/Gameplay - Third-Person Yaw Convention and Tick-Order Contract

❌ WRONG:
Using manual planar yaw sign formulas that diverge from engine quaternion/Euler conventions, and preserving camera/character decoupling only before movement rotation so the same fixed tick re-couples camera yaw through parent rotation

✅ CORRECT:
Derive yaw basis vectors from quaternion yaw (or equivalent convention-consistent math), keep planar-forward->yaw extraction sign-consistent with that convention, and preserve attached camera world yaw after character rotate-to-move writes in the same fixed update

RULE:
Third-person camera-relative facing math and camera decoupling must be convention-consistent and ordered so character movement rotation cannot modify camera world yaw within the same tick

---


### Physics/Gameplay - Third-Person Euler Feedback and Gimbal-Lock Contract

❌ WRONG:
Decomposing quaternions to Euler angles in high-frequency control paths (camera yaw preservation, character yaw extraction) each tick, then recomposing, which can introduce singularity behavior/jitter near high pitch

✅ CORRECT:
Use quaternion-planar direction math for yaw extraction (`GetForward` projected on XZ), keep camera pitch/yaw in persistent state accumulators, and apply yaw corrections from those accumulators without per-tick Euler decomposition

RULE:
Third-person controller/camera runtime updates must avoid Euler decomposition feedback loops; yaw should be derived from planar quaternion directions and pitch should remain state-driven

---


### Physics/Gameplay - Camera-Attached Input Direction Contract

❌ WRONG:
Always rotating character movement input by the active play camera basis, even when that camera is not attached to the controlled character

✅ CORRECT:
Apply camera-relative movement only when the active play camera entity is attached (directly or through hierarchy ancestry) to that character; otherwise keep default world input direction mapping

RULE:
Character controller camera-relative movement must be attachment-gated per controlled entity to avoid cross-character/input-frame regressions

---


### Physics/Gameplay - Scripted Movement Basis and Orbit Camera Ownership Contract

❌ WRONG:
Disabling camera-relative movement whenever controller intent is script-driven, and letting `CharacterControllerSystem` write active-camera look/yaw while `OrbitCameraSystem` already owns that camera rig

✅ CORRECT:
Apply camera-relative movement from attached active-camera planar yaw for both native and script-driven controller intent, and treat orbit-controlled cameras as single-owner (`OrbitCameraSystem`) so controller logic only consumes basis data and never writes camera transform/yaw

RULE:
Third-person movement basis ownership and camera transform ownership are separate concerns: input basis may be shared, but orbit camera transforms must have one authoritative writer

---


### Physics/Gameplay - Captured Mouse-Look Input Source Contract

❌ WRONG:
Driving fixed-step camera look directly from absolute cursor-position deltas only, which can react to keyboard/focus-induced cursor perturbations in captured mode and cause key-triggered micro-rotation stutter

✅ CORRECT:
Keep once-per-sample look integration for fixed substep safety, but gate applied look deltas on actual raw mouse motion (`MouseDeltaX/Y`) so only real mouse movement rotates camera

RULE:
Captured play-camera rotation must be mouse-motion-authoritative; keyboard input and cursor jitter must never generate look yaw/pitch deltas

---


### Physics/Gameplay - Look Smoothing Tail Ownership Contract

❌ WRONG:
Continuing to integrate camera yaw/pitch from smoothed look accumulators after raw mouse delta reaches zero, which causes residual camera drift/stutter during key-only movement

✅ CORRECT:
When raw mouse delta is zero, clear look smoothing accumulators and skip look integration so camera rotation halts immediately until new mouse motion arrives

RULE:
Look smoothing may filter active mouse motion only; it must not create autonomous camera rotation in frames without raw mouse movement

---


### Gameplay/Scene - Play-Mode Transform Order vs Camera Stability Contract

❌ WRONG:
Rendering active runtime camera orientation from world matrices that were evaluated before gameplay subsystem writes in the same frame, causing key-driven micro-rotation artifacts that can be mistaken for gimbal lock

✅ CORRECT:
After play-mode gameplay updates (fixed/update subsystem writes), refresh transform hierarchy once more before render camera extraction so camera/character world transforms are same-frame coherent

RULE:
Camera stability under key-only movement depends on same-frame transform coherence; avoid one-frame world-matrix lag between gameplay writes and render camera sampling

---


### Editor/Debug - Selected Camera Frustum Simplification Contract

❌ WRONG:
Removing too much frustum structure (for example both side connectors and perspective origin rays) for selected cameras so overlays become hard to perceive from common view angles

✅ CORRECT:
Use a simplified selected-camera frustum overlay that preserves readable depth cues (near/far planes + side connectors) while omitting high-noise extras (perspective origin rays)

RULE:
Selected-camera frustum debug should prioritize authoring readability over maximal diagnostic detail

---


### Editor/Debug - Selected Camera Frustum Visibility Contract

❌ WRONG:
Hiding all camera frustum debug geometry when the global toggle is off, including the currently selected camera entity

✅ CORRECT:
Always render selected camera frustum debug in edit mode so camera authoring has immediate visual feedback, while non-selected camera frustums still follow the global toggle

RULE:
Selected camera entities must force frustum debug visibility in edit mode regardless of the global camera-debug toggle

---


### Editor/Runtime Render - Frustum Culling Camera Source Contract

❌ WRONG:
Building frustum-culling tests from editor camera matrices while renderer view is driven by runtime/play camera

✅ CORRECT:
Build frustum-culling frustum from the same active render camera view-projection used by `SetViewProjection` each frame

RULE:
Visibility culling camera source must be identical to active renderer camera source in both edit and play modes

---


### Editor/Debug - Play Mode Frustum Overlay Gating

❌ WRONG:
Rendering editor camera frustum debug overlays during play mode, polluting runtime view output

✅ CORRECT:
Gate camera frustum debug rendering to edit mode only while preserving toggle behavior for edit-time diagnostics

RULE:
Editor-only debug frustum overlays must be disabled when editor enters play mode

---


### Runtime/Scene Bootstrap - Camera Transform Ownership Contract

❌ WRONG:
Creating or loading camera entities without `TransformComponent`, leaving camera authoring without transform controls and preventing gizmo placement

✅ CORRECT:
Ensure startup/default camera entities always include transform data and backfill missing transforms on loaded camera entities from legacy/default scenes

RULE:
Every camera entity intended for editor authoring/runtime view selection must own both `CameraComponent` and `TransformComponent`

---


### Editor/Debug - Camera Frustum Edge Completeness

❌ WRONG:
Rendering only near/far plane slabs without connector edges, making frustum volume orientation and extent ambiguous in 3D scenes

✅ CORRECT:
Render near/far planes plus frustum edge connectors (and perspective origin rays) so debug volume shape is spatially explicit

RULE:
Camera frustum debug overlays must include edge connectivity, not plane faces alone

---


### Editor/Debug - Camera Plane Visualization Contract

❌ WRONG:
Drawing camera debug planes from editor camera state or raw component orientation only, ignoring entity transform-driven camera pose used at runtime

✅ CORRECT:
Build camera plane overlays from authored `CameraComponent` projection data and resolve world pose from `TransformComponent` when present so debug matches scene behavior

RULE:
Camera debug overlays must represent authored scene camera projection + transform state, not editor-view camera state

---


### Editor/Play Mode - Scene Camera Activation Contract

❌ WRONG:
Allowing play mode to fall back to editor camera when scene camera entities exist but none is marked active (for example, new camera entities defaulting inactive)

✅ CORRECT:
Ensure editor-authored camera creation produces an active camera, and ensure play-mode runtime bootstrap auto-activates a scene camera when cameras exist but active flag state is unset

RULE:
If a scene contains camera entities, runtime play entry must guarantee at least one active scene camera so authored game view drives rendering

---


### Editor/Gizmos - ImGuizmo Manipulate Parameter Contract

❌ WRONG:
Passing snap increments as the 6th `ImGuizmo::Manipulate(...)` argument (delta-matrix output pointer)

✅ CORRECT:
Pass `nullptr` (or a real 4x4 delta buffer) in arg 6 and pass snap increments in arg 7 (`snap`)

RULE:
`ImGuizmo::Manipulate` argument ordering must be respected exactly; never pass small snap arrays into the delta-matrix slot

---


### Editor/UI - Viewport Toolbar Visual Contract

❌ WRONG:
Implementing viewport tool controls as large stacked collapsible sections that break the expected compact editor-toolbar visual language

✅ CORRECT:
Use a compact top toolbar with grouped buttons, clear active states, and lightweight dropdown popups for option sets (pivot/space/snap increments)

RULE:
Viewport manipulation controls must preserve modern-engine toolbar ergonomics and density; feature-complete but bulky form-style layouts are a UI regression

---


### Editor/UI - Viewport Rect Ownership Contract

❌ WRONG:
Feeding gizmo projection/hit-test rect from window content origin after adding extra UI bands (toolbars) above the scene image

✅ CORRECT:
Always source gizmo rect from the actual rendered viewport image rectangle (`imageMin` + image size)

RULE:
Any viewport UI chrome changes (toolbars/overlays) must not change gizmo/world projection mapping; gizmo rect must remain image-anchored

---


### Editor/UI - Popup Draw List Ownership Contract

❌ WRONG:
Rendering custom popup row text/icons through the parent toolbar window draw list after `BeginPopup(...)`, which leaves the popup hit targets alive but the visible content clipped or missing.

✅ CORRECT:
When a popup uses custom `AddText` or `AddImage` drawing, fetch the draw list from the popup window after `BeginPopup(...)` and render row visuals there.

RULE:
Custom-drawn ImGui popup content must use the popup window's draw list, not the parent control's draw list.

---


### Editor/Rendering - Grid Depth Contract

❌ WRONG:
Rendering editor grid through ImGui/ImGuizmo overlay paths when depth-tested world occlusion is expected

✅ CORRECT:
Render editor helper grid through the renderer scene pipeline so it participates in depth testing against scene depth

RULE:
World-space helper visuals that should be occluded by scene geometry must be scene-rendered, not draw-list overlays

---


### Editor/Rendering - Grid Visual Contract

❌ WRONG:
Rendering editor grid with shaded mesh/material paths that produce a textured plane appearance

✅ CORRECT:
Render editor grid as line-based wire geometry through the editor wire primitive overlay pipeline

RULE:
Editor grid must remain a wireframe helper visual; textured/surface-looking grid presentation is a regression

---


### Physics/Gameplay - Mesh Sweep Contact Response Contract

❌ WRONG:
Using mesh capsule contacts with triangle->capsule normals and deepest-penetration selection only, then accepting fraction-0 support start-overlap as an unconditional sweep stop during horizontal movement

✅ CORRECT:
Return mesh sweep normals in the same capsule->obstacle convention as primitive contacts, prioritize contact normals that align with sweep approach for blocking response, and skip horizontal fraction-0 support early-out when it is non-blocking so forward blockers can still be found

RULE:
Character-controller sweeps against mesh colliders must preserve primitive contact semantics (normal orientation, blocker prioritization, and start-overlap handling) or lateral barriers will be bypassed while support grounding still appears correct

---


### Editor/UI - ImGui Label Collision Contract

❌ WRONG:
Using identical visible labels for multiple widgets in the same ImGui scope (for example, a `CollapsingHeader("Add Foliage Type")` and a `Button("Add Foliage Type")`), which causes ID collisions and unstable interaction behavior.

✅ CORRECT:
Keep the visible text as needed, but assign distinct hidden IDs (`##Suffix`) to every potentially colliding widget so each control has a unique ImGui ID.

RULE:
Every ImGui interactive widget must have a unique ID within its scope; when labels repeat, use hidden ID suffixes (`##...`) to prevent collisions.

---


### Physics/Gameplay - Controller Sweep Reuse Contract

❌ WRONG:
Running unconditional post-move overlap recovery and full ground probes even when movement sweeps already provide valid walkable support information

✅ CORRECT:
Gate expensive post-move overlap recovery to frames that actually moved/collided, and reuse vertical movement walkable contacts as a grounded hint when jump-takeoff and distance constraints allow it

RULE:
Character controller grounding should consume existing sweep evidence before issuing extra probes, while preserving jump-takeoff and slope invariants

---


### Physics/Gameplay - Adaptive Sweep Stepping Contract

❌ WRONG:
Keeping a high fixed minimum sweep step count for all capsule queries, so tiny grounding and stabilization probes burn the same budget as long movement sweeps

✅ CORRECT:
Use distance-aware adaptive minimum step counts and refine the first hit interval to recover precise contact fraction without paying full fixed-step cost

RULE:
High-frequency controller sweeps must scale step count with travel distance and preserve hit precision via bounded refinement

---


### Physics/Gameplay - Mesh Query Candidate Filtering

❌ WRONG:
Keeping mesh raycast/sweep contact tests on full triangle scans after collider-level broadphase filtering, which still causes heavy-map controller stalls

✅ CORRECT:
Cache triangle acceleration data per world mesh state (triangle bounds plus spatial lookup) and collect candidate triangles per query bounds before narrow contact tests

RULE:
Dense-mesh gameplay queries must perform triangle-level candidate filtering; full-triangle traversal in high-frequency controller paths is a regression

---


### Physics/Gameplay - Runtime Mesh Contact Shape Contract

❌ WRONG:
Treating authored `ColliderType::Mesh` runtime contacts as primitive box bounds in fixed-step narrowphase, which makes scaled terrain and other transformed mesh colliders resolve against their coarse bounds instead of the transformed mesh surface

✅ CORRECT:
Use transformed runtime mesh triangles for supported primitive-vs-mesh runtime contacts, and only fall back to bounds-based contact when no mesh triangle source is available or the pair is still unsupported

RULE:
Runtime physics must not silently downgrade mesh colliders to bounds-only contacts when a valid mesh collision source exists; scaled mesh terrain must resolve against transformed mesh geometry

---


### Physics/Gameplay - Character Controller Capsule Scale Contract

❌ WRONG:
Using authored capsule `radius` and `height` directly for character-controller sweeps, overlap recovery, and ground probes while the same controller already applies transform scale to `centerOffset`, which makes play-mode collision feel offset or undersized when the controller entity is scaled

✅ CORRECT:
Derive controller sweep/probe capsule dimensions from the current transform scale: use planar scale for radius, vertical scale for body height, and reuse those scaled dimensions consistently for feet-center offset, movement sweeps, overlap recovery, and ground probes

RULE:
Character-controller query dimensions must stay in the same scaled space as the resolved controller center; do not mix scaled center offsets with unscaled capsule radius or height

---


### Editor/Physics - Mesh Collider Load Hydration Contract

❌ WRONG:
Opening or cloning older scenes into play mode without repairing mesh-collider metadata from the referenced mesh asset, leaving `ColliderType::Mesh` entries with missing runtime path/bounds data or omitting auto-generated mesh colliders that the asset descriptor expects

✅ CORRECT:
After scene load and before play-mode simulation, hydrate mesh collider metadata from the owning mesh asset: repair runtime path and imported bounds for existing mesh colliders, and add the generated mesh collider when the mesh asset is authored with `generateCollisions`

RULE:
Scene-open and play-mode bootstrap must repair mesh-collider asset metadata before physics runs; stale or legacy scene records must not silently degrade mesh collision to bounds fallback or no-collider behavior

---


### Physics/Gameplay - Query Path Must Reuse Broadphase

❌ WRONG:
Running controller and gameplay sweeps through full ECS collider scans (`PhysicsQueries`) while physics contact generation already maintains a broadphase, causing severe cost amplification on dense maps

✅ CORRECT:
Provide a frame-scoped broadphase query context and iterate only broadphase-overlapping candidate colliders for sweeps/raycast/overlap in high-frequency gameplay paths

RULE:
High-frequency physics queries (character movement, grounding, short probes) must consume broadphase candidate filtering instead of full-world collider iteration

---


### Scene Persistence - Serializer Version Gate Sync

❌ WRONG:
Hardcoding scene format version in save and load paths separately (for example save writes `GENESIS_SCENE 36` while load only accepts `<= 35`), causing valid scenes to fail with `SceneSerializerError::InvalidFormat`

✅ CORRECT:
Use a single canonical `kCurrentSceneVersion` (and min version constant) consumed by both `SaveWorld` header emission and `LoadWorld` version validation

RULE:
Scene serializer version acceptance must be defined once and shared between save/load; bumping scene format must only require updating the canonical version constant

---


### Scene Persistence - OpenScene InvalidFormat Regression Guard

❌ WRONG:
Changing serialized scene token layouts (field order/count/meaning) without keeping save/load token contracts synchronized and backward-compatible, so Editor scene open fails with `SceneSerializerError::InvalidFormat` (`error=3`) on authored `.gscene` files

✅ CORRECT:
When modifying any scene token payload (for example `TFP`, `TFT`, `E`, terrain/foliage records), update writer and parser in the same change, preserve backward compatibility for existing scene files (or version-gate the new layout), and validate by reopening at least one pre-change scene plus one newly saved scene

RULE:
Scene token contract changes must be atomic and compatibility-checked: update save+load together, keep legacy parse path (or explicit version gate), and always run an open-scene roundtrip check before completion

---


### Editor/Input - Entity Deletion Must Be Undoable

❌ WRONG:
Destroying selected entities directly from hierarchy/context/shortcut handlers (`Registry::DestroyEntity`) instead of routing through editor commands

✅ CORRECT:
Route all editor deletion entry points through `DeleteEntityCommand`, and snapshot deleted-entity component data so undo restores a fully authored entity

RULE:
Entity deletion in editor UI must always go through undo/redo command execution; direct registry destroy from panel input handlers is a regression

---


### Editor/Input - Viewport Keyboard Movement Requires Focus

❌ WRONG:
Allowing viewport camera keyboard movement when the viewport is only hovered

✅ CORRECT:
Gate viewport keyboard camera movement on viewport focus (click-to-focus) while preserving hover behavior for non-keyboard interactions

RULE:
Camera movement keys must respond only when the viewport panel is focused, never on hover-only state

---


### Editor/Rendering – Particle Shape Visualizer Space Contract

❌ WRONG:
Drawing particle shape debug gizmos with centered/rotated defaults that do not match the emitter sampling space (for example cone not anchored at emitter origin, hemisphere not restricted to +Y)

✅ CORRECT:
Match each gizmo primitive transform to the particle emitter's actual local-space sampling contract before applying entity world transform/scale

RULE:
Particle debug visualizers must represent the true spawn volume orientation/offset, not just a roughly similar primitive

---


### Rendering – Transparent Draw Order For Depth Buildup

❌ WRONG:
Sorting transparent scene draws only by instancing/material compatibility, which breaks back-to-front alpha compositing for dense effects like particles

✅ CORRECT:
Sort transparent draws back-to-front using camera distance (with stable state-based tie-breakers), while keeping opaque draws sorted for batching

RULE:
Transparent alpha-blended draws must preserve depth-aware back-to-front ordering; batching order must not override compositing correctness

---


### Architecture/Editor – New Component Integration Completeness

❌ WRONG:
Adding a new ECS component only in one surface (for example menu + inspector) while missing serializer, world-clone, duplicate, or startup-scene transfer paths

✅ CORRECT:
When introducing a component, wire it end-to-end across scene save/load versioning, editor/runtime registry copy helpers, duplicate/prefab flows, and startup/world bootstrap copy paths

RULE:
Every new component must be integration-checked across all entity copy/persistence seams; partial wiring is considered a regression even if UI authoring appears to work

---


### Rendering/Architecture – Visual Component Submission Parity

❌ WRONG:
Shipping a visual ECS component with editor authoring + serialization but no renderer submission path, so entities exist and persist but nothing appears in-world

✅ CORRECT:
When a component is meant to be visible, wire at least one concrete render submission path in both editor scene rendering and runtime scene rendering (or a shared lower-layer submission seam used by both)

RULE:
Visual component work is incomplete until world-visible submission parity is validated across editor and runtime loops

---


### Core Math – Vec Wrapper/GLM Temporary Type Safety

❌ WRONG:
Calling wrapper-only helpers (for example `NormalizedSafe`) directly on expressions that come from GLM operator results, where the temporary type is `glm::vec3` instead of `Vec3`

✅ CORRECT:
When chaining wrapper helpers after mixed expressions, explicitly materialize a `Vec3` temporary first, then call wrapper methods on that typed value

RULE:
Before calling Genesis wrapper-only vector helpers, ensure the value is explicitly a Genesis `Vec*` type, not an implicit GLM temporary

---


### Rendering – Translucent Opacity Source Contract

❌ WRONG:
Always deriving translucent output opacity from albedo texture alpha, even when material alpha mode is `Opaque`

✅ CORRECT:
For translucent shading, use authored material opacity (`baseColor.a`) in opaque alpha mode, and only fold in texture alpha when alpha mode explicitly requires it (`Transparent`/`Masked`)

RULE:
Texture alpha must be opt-in via alpha mode; opaque alpha mode cannot be made invisible by texture alpha payloads

---


### Rendering – Screen-Space Refraction Scene Source

❌ WRONG:
Sampling the live scene color attachment from the same transparent pass that is still writing that attachment

✅ CORRECT:
Snapshot opaque-lit scene color into a separate image before refractive transparent draws, and sample that snapshot instead of the active color attachment

RULE:
Screen-space refraction must sample a stable scene-color snapshot, never the color attachment currently being written

---


### Rendering – Refraction Opacity Contract

❌ WRONG:
Using material alpha as refraction intensity while forcing opaque output (`out alpha = 1`) in the refraction pass

✅ CORRECT:
Keep material alpha as transparency/coverage for blending, and drive refraction look with separate controls (here: `Refraction IOR`/`Refraction Thickness`, encoded via `specular`/`roughness`)

RULE:
Refraction distortion strength and surface opacity must be decoupled; alpha maps should remain compositing controls, not refraction-strength controls

---


### Editor/Scene Persistence – Scene Settings Ownership

❌ WRONG:
Persisting scene-authored render or post-process settings in `.editor_settings.cfg`, or dropping those components during startup-scene registry transfer

✅ CORRECT:
Keep render and post-process settings scene-local only, copy them through every scene-load path, and backfill default scene-owned settings entities only when a legacy scene has none

RULE:
Render/post settings belong to the scene contract, never to global editor preferences

---


### Rendering – Deferred Pass Boundaries

❌ WRONG:
Leaving a live deferred stage's attachment setup, layout transitions, and render-target contract embedded inline inside the main frame function

✅ CORRECT:
Extract each live deferred stage behind explicit private helpers that own its setup and post-pass transitions before changing behavior

RULE:
Stabilize fragile renderer paths by creating explicit pass boundaries first; behavior changes come after ownership is clear

---


### Rendering – Deferred MSAA Contract

❌ WRONG:
Average-resolving packed deferred normals or material metadata just because the scene still looks acceptable

✅ CORRECT:
Use a per-sample-safe deferred/MSAA design for packed attachments, such as selecting a representative sample from multisampled depth and copying packed data from that exact sample; if that resolve stage is unavailable, fall back explicitly to 1x

RULE:
Packed deferred attachments must never use arithmetic resolve; use representative-sample/custom resolve, or disable deferred MSAA explicitly

---


### Rendering – Deferred Metadata Ownership

❌ WRONG:
Encoding deferred alpha/material classification in unrelated shading targets such as normal alpha or emissive alpha

✅ CORRECT:
Store deferred classification metadata in an explicit attachment or similarly explicit contract so lighting/debug paths do not depend on borrowed color-channel semantics

RULE:
Deferred material metadata must have explicit ownership instead of piggybacking on unrelated shading channels

---


### Rendering – RT Wind Candidate Confirmation

❌ WRONG:
Confirming RT shadow candidate hits against undeformed BLAS triangles when wind deformation is active in vertex shaders

✅ CORRECT:
Feed wind parameters into RT per-draw metadata and confirm candidate intersections against wind-deformed triangle positions in the RT shadow compute path before accepting occlusion

RULE:
When wind deforms raster geometry, RT shadow candidate acceptance must evaluate the same deformation model so occlusion follows animated geometry without requiring CSM fallback

---


### Rendering – RT Metadata ABI Packing

❌ WRONG:
Uploading C++ RT draw metadata with one struct stride while consuming it in GLSL with a different SSBO layout/alignment stride (`std430` padding drift)

✅ CORRECT:
Use a matching GLSL layout (`scalar` here) for the RT draw metadata buffer and enforce C++ `offsetof`/size static asserts for the full ABI contract

RULE:
RT metadata buffer layout must be explicitly ABI-locked across C++ and GLSL; packing drift is a device-loss class bug

---


### Scripting – Runtime Component Ref Hygiene

❌ WRONG:
Copying runtime script components with live Lua registry references (`chunkRef`, callback refs, state refs) between registries/entities

✅ CORRECT:
Reset all Lua runtime refs to `kLuaNoRef` when duplicating/cloning entities or registry snapshots; keep only persisted authoring data (script path + authored state)

RULE:
Lua registry references are VM-local and must never be copied across worlds/sessions

---


### Scripting – Transform Math Compatibility

---


### Editor/UI - Asset Browser Internal Artifact Visibility Contract

❌ WRONG:
Relying only on parsed extension fields in one scan path, allowing generated artifacts like `.gena`/`.genasset` to slip into Asset Browser listings through alternate listing paths.

✅ CORRECT:
Apply a deterministic filename-suffix hide rule for `.gena` and `.genasset` in all Asset Browser enumeration paths, and keep a defensive render-time skip for internal artifact entries.

RULE:
Editor Asset Browser must never display generated `.gena`/`.genasset` artifacts as user-visible source assets.

❌ WRONG:
Using `Vec3` compound operators in contexts where GLM template resolution can instantiate incompatible scalar conversions

✅ CORRECT:
Use explicit vector expressions (`a = a + b`) in cross-module Lua bridge code when compiler overload resolution is ambiguous

RULE:
Prefer explicit Vec math forms in scripting bindings to avoid GLM/MSVC template conversion regressions

---


### Scripting – Inspector Script Assignment Contract

❌ WRONG:
Allowing Script inspector add flows (drag-drop or browse) to overwrite an already assigned `scriptPath`

✅ CORRECT:
Treat script assignment as add-only when `scriptPath` is empty; require explicit clear/remove before assigning a different script

RULE:
Script inspector must not silently replace existing scripts from drag-drop or browse actions

---


### Scripting – Multi-Slot Execution Contract

❌ WRONG:
Keeping script execution, serialization, or Lua-ref sanitization logic hardcoded to a single script field after introducing multi-script authoring

✅ CORRECT:
Iterate every `ScriptComponent::ScriptInstance` in runtime tick/event paths, scene persistence paths, and editor clone/undo sanitization paths

RULE:
When script authoring is multi-slot, all runtime and editor data paths must process every script slot consistently

---


### Scripting – Prefab Instantiate Script Coverage Contract

❌ WRONG:
Serializing `Gameplay::ScriptComponent` into prefab files but omitting it from the manual viewport prefab-instantiation copy path, so placed prefab instances lose their scripts even though the prefab asset saved correctly.

✅ CORRECT:
Any manual prefab instantiate/copy path must include `Gameplay::ScriptComponent` and sanitize Lua runtime refs/state the same way as the editor clone helpers.

RULE:
Prefab placement paths must preserve script-slot coverage parity with scene serialization; copying a prefab into the live registry cannot drop `ScriptComponent`.

---


### Scripting – Public/Private Numeric Variable Channel Contract

❌ WRONG:
Mixing script-authored public and private numeric variables in one shared map, exposing internal/private runtime variables as editable inspector fields, or binding `Script.Get/Set*` calls to the wrong script slot.

✅ CORRECT:
Keep separate per-slot maps for public and private numeric variables, expose only public values as editable inspector controls, keep private values non-editable/read-only, and resolve all variable access against the active executing script slot.

RULE:
Lua numeric variable channels must preserve per-script-slot isolation and privacy boundaries (`public` editable, `private` runtime-owned).

---


### Editor/Viewport - Render Size Versus Display Size Contract

❌ WRONG:
Using one viewport size value for both offscreen render-target allocation and the drawn ImGui image rect, while only updating the editor camera aspect from that value. This makes `Stretch to Fit` behave like a camera reprojection in edit mode, leaves play mode on a different projection path, and collapses `Original Centered` into `Max Aspect Fit` whenever the render size follows the panel.

✅ CORRECT:
Keep a stable render-size source for the offscreen viewport, compute the drawn image rect separately per scaling mode, apply the current offscreen render size to the active render camera path used for both edit and play rendering, and for `Original Centered` preserve native-size presentation by cropping through a centered viewport UV window instead of scaling down to aspect-fit.

RULE:
Viewport scaling modes must separate render-target sizing from presentation sizing; the active render camera aspect must follow the offscreen render size, not the UI image rect, and centered/native presentation must crop through shared UV mapping so overlays, picks, and gizmos stay aligned.

---


### Editor – Asset Browser View Parity

❌ WRONG:
Applying drag-drop support changes only in one Asset Browser rendering path (list or grid) while the other path has separate drag logic

✅ CORRECT:
Keep list-view and grid-view drag-source behavior in sync whenever adding a new draggable asset class

RULE:
Asset Browser features must be implemented in both view branches to avoid mode-specific regressions

---


### Editor/UI - Asset Browser Drag-Move Source Path Contract

❌ WRONG:
Using runtime-only drag payload fields as the source for filesystem move operations, which can resolve imported logical assets to runtime/library artifact paths instead of source paths.

✅ CORRECT:
Publish an explicit source path in the shared asset-browser drag payload and use that field for file/folder move targets, while preserving existing logical payload fields for viewport/inspector drops.

RULE:
Asset Browser filesystem drag-move operations must resolve source entries from a dedicated source-path payload field, not from runtime artifact paths.

---


### Editor/UI - Asset Browser Multi-Selection Action Contract

❌ WRONG:
Implementing Ctrl multi-selection only in one view mode or executing delete/duplicate/drag actions from a single active entry while ignoring the selected set.

✅ CORRECT:
Keep list/grid Ctrl-selection behavior in sync and route delete/duplicate/drag-move operations through one shared selected-entry collector (with current-directory scoping and nested-drag source pruning).

RULE:
Asset Browser multi-selection actions must use one shared selected-set path in both list and grid modes, with no per-frame dynamic allocation for selection tracking.

---


### Editor/UI - Asset Browser Selection State Footprint Contract

❌ WRONG:
Storing one full path buffer per potential entry (`kMaxEntries x 512`) inside `AssetBrowserPanel` selection state, inflating `EditorApp` object footprint and destabilizing startup in stack-allocated app flows.

✅ CORRECT:
Represent multi-selection with compact per-entry flags/count plus one primary selected path string, and derive selected entries from current directory cache when performing bulk actions.

RULE:
Editor panel selection state must remain compact; avoid large per-entry path-buffer arrays in panel members.

---


### Editor/UI - Asset Browser Scene Open + Settings Persistence Contract

❌ WRONG:
Handling scene-file double-click only as local panel selection state (no open request), and keeping thumbnail size purely in panel runtime state so it resets on next editor launch.

✅ CORRECT:
Emit an explicit scene-open request from Asset Browser double-click (list/grid parity) and consume it in `EditorApp` through the existing scene loading path; persist thumbnail size in `.editor_settings.cfg` with load/save integration.

RULE:
Asset Browser interactions that affect application state must bridge panel-to-app via explicit consume requests, and user-tuned panel settings must be serialized through editor settings.

---


### Editor/UI - Asset Browser Source-Asset Activation Contract

❌ WRONG:
Implementing source-asset activation in only one Asset Browser view path (list or grid), or wiring activation only to one item hit area (for example icon-only in grid) while users can also double-click the label/row.

✅ CORRECT:
Handle source-asset activation only inside list/grid double-click branches, with icon/label (grid) and icon/row (list) parity, then bridge panel-to-app actions through explicit consume requests consumed by `EditorApp` (for example Material Editor or Animation System open requests).

RULE:
Source-asset activation must be explicit, double-click gated, and behaviorally identical across Asset Browser list/grid views.

---


### Editor/UI - Asset Browser Grid Card Layout Contract

❌ WRONG:
Keeping grid entries as square icon buttons with the logical asset label rendered outside the card, or letting wrapped asset names change each card's height independently, which leaves no dedicated footer space for type information and makes card restyling drift from the actual interactive hit area.

✅ CORRECT:
Treat each grid entry as one taller rounded card item with one fixed height, keep the preview/icon anchored high in the card, reserve a fixed in-card title region for wrapped asset names, and use the footer area for logical asset type labels only on asset cards that need it.

RULE:
Asset Browser grid styling changes must preserve one unified card hit area, fixed card height across entries, and footer/border treatments that match the entry kind instead of forcing asset-specific chrome onto folders.

---


### Editor/UI - Asset Browser Show in Explorer Path Canonicalization Contract

❌ WRONG:
Passing raw browser entry paths directly to `explorer /select` without canonicalization, relying on process working directory/path separator quirks.

✅ CORRECT:
Resolve entry path to absolute, normalize it, convert to OS-preferred separators, then invoke Explorer selection.

RULE:
All file-manager launch actions from editor UI must canonicalize paths before shell invocation.

---


### Architecture – Material Source Ownership

❌ WRONG:
Keeping `.gmat` path resolution, load/save, and texture-asset resolution logic in editor-only helpers while engine/runtime material flows also depend on that contract

✅ CORRECT:
Own canonical `.gmat` resolution and serialization below the Editor layer (`Engine/Scene` here), and let editor code call that API or expose thin compatibility wrappers only

RULE:
Material source IO and asset-resolution policy must live below Editor so runtime and editor paths cannot drift into separate material contracts

---


### Architecture – Shared Material Resolution

❌ WRONG:
Letting `EditorApp` and `MainLoop` maintain separate base material resolution paths for material assets, importer-extracted slot `.gmat` fallback, and runtime texture-slot binding

✅ CORRECT:
Centralize base effective-material resolution and runtime texture binding in one shared engine/runtime helper, then layer editor-only live overrides or source-image fallback on top without forking the contract

RULE:
Material asset resolution, imported-slot fallback, and draw-packet material application must share one lower-layer resolver so editor and runtime cannot drift into different behavior

---


### Architecture – Runtime Scene Submission Boundary

❌ WRONG:
Letting ECS mesh query, skinning upload, submesh expansion, culling, material application, and renderer submission keep growing inline inside `MainLoop::Run`

✅ CORRECT:
Extract the live runtime scene mesh submission path behind dedicated helpers first, then change renderer data contracts or residency policy from that seam

RULE:
Stabilize the ECS-to-renderer submission boundary by giving visible scene mesh submission one ownership point before broader renderer refactors

---


### Architecture – Runtime Scene Submission Gather/Flush

❌ WRONG:
Letting runtime scene submission helpers read ECS and issue renderer submissions in the same pass so later batching or packet work still depends on ECS-owned traversal state

✅ CORRECT:
Gather visible scene mesh submissions into a runtime-owned frame packet list first, then flush that list into the current renderer API in a separate pass

RULE:
Before changing batching or renderer packet formats, establish a runtime-owned gather/flush seam so ECS extraction and renderer submission can evolve independently

---


### Architecture – Runtime Scene Submission Preparation

❌ WRONG:
Letting runtime draw flush keep resolving texture slots or triggering first-use mesh cache uploads per draw after a gather/flush seam already exists

✅ CORRECT:
Sort runtime-owned visible packets by stable batch/material identity, prepare unique mesh and texture residency once in an explicit preparation pass, then let flush only translate prepared packets into renderer draw descriptors

RULE:
Once runtime owns visible mesh packets, per-draw residency work must move into a dedicated preparation phase and the packet must carry stable material identity for future batching work

---


### Rendering – Shared GPU Material ABI

❌ WRONG:
Hand-copying the `GpuMaterial` SSBO layout across multiple shaders and validating the C++ side with only a total-size assert

✅ CORRECT:
Use one shared GLSL include for the material buffer layout, make shader builds depend on shared include files, and back the C++ struct with explicit field-offset asserts

RULE:
The GPU material buffer ABI must have a single GLSL source of truth plus explicit C++ offset validation so shader and renderer material layouts cannot drift independently

---


### Rendering – Shared GPU Transform/Draw ABI

❌ WRONG:
Hand-copying `GpuTransform` or `GpuDrawParameters` across vertex shaders and validating the C++ side with only total-size asserts

✅ CORRECT:
Use shared GLSL includes for transform and per-draw indirection buffers, and back the C++ structs with explicit field-offset asserts

RULE:
The GPU transform and draw-parameter SSBO ABIs must have single GLSL sources of truth plus explicit C++ offset validation so vertex-shader and renderer layouts cannot drift independently

---


### Scripting – Runtime Path Resolution

❌ WRONG:
Loading authored script paths directly with `luaL_loadfile` and assuming editor working directory equals repository root

✅ CORRECT:
Resolve project-relative script paths at runtime (including parent-directory probing) before load/write-token checks

RULE:
Lua script loading must be independent of process launch directory

---


### Vulkan – Image Layout & Lifetime

❌ WRONG:
Reusing layout/initialized state after image recreation

✅ CORRECT:
Reset all layout/initialized flags when recreating GPU images

RULE:
Images must be treated as `UNDEFINED` after recreation

---


### Vulkan – Swapchain Lifecycle

❌ WRONG:
Recreating swapchain every frame

✅ CORRECT:
Recreate only on resize or `VK_ERROR_OUT_OF_DATE_KHR`

RULE:
Swapchain creation must never be inside the render loop

---


### Vulkan – Descriptor Validity

❌ WRONG:
Binding descriptors expecting `GENERAL` when image is `UNDEFINED`

✅ CORRECT:
Ensure descriptor layout matches actual image layout at all times

RULE:
Descriptor expectations must always match real GPU state

---


### Vulkan – FrameGraph Transient Lifetime

❌ WRONG:
Reusing pooled transient frame-graph images across different frames in flight by marking the whole pool available every frame

✅ CORRECT:
Keep transient frame-graph image pools isolated per frame slot, or retire shared transient images only after the owning frame fence completes

RULE:
Transient render targets must never be aliased across in-flight frames without explicit GPU-completion retirement

---


### Vulkan – Bindless Slot Retirement

❌ WRONG:
Returning a live bindless texture slot to the global free-list immediately after rebinding a replacement resource while older in-flight frames may still reference the old slot

✅ CORRECT:
Retire released bindless slots against the owning frame slot and reuse them only after that frame fence has completed

RULE:
Bindless descriptor-slot reuse must be deferred until GPU completion of the last frame that could still reference the old binding

---


### Rendering – Draw Index Ownership

❌ WRONG:
Letting bindless scene, selection, or shadow shaders infer material-table or selection-table ownership directly from draw order

✅ CORRECT:
Route per-draw material and selection lookup through an explicit draw-parameter indirection record, even when the current migration still maps draw order 1:1 to those tables

RULE:
Draw order must never be the hidden ownership key for material or selection data; establish explicit per-draw indirection before changing table residency

---


### Vulkan – Renderer-Owned Bindless Slot Lifecycle

❌ WRONG:
Releasing and re-registering renderer-owned internal textures on every fully-idle viewport rebuild, or open-coding live replacement logic without a single retirement policy

✅ CORRECT:
Update renderer-owned bindless slots in place during fully-idle rebuilds, and only allocate a replacement slot when a live in-flight swap requires the old slot to stay valid until its frame fence retires

RULE:
Renderer-owned bindless slots need explicit ownership helpers: idle rebuilds keep slot identity stable, live swaps allocate-and-retire, and raw register/unregister calls stay confined to that lifecycle layer

---


### Rendering – Active Pipeline

❌ WRONG:
Fixing a shader that is not bound at runtime

✅ CORRECT:
Verify active pipeline/shader before making changes

RULE:
Never modify inactive shader paths

---


### Rendering – Pipeline Compatibility

❌ WRONG:
Using mismatched attachment formats in pipelines

✅ CORRECT:
Match pipeline formats exactly to render targets

RULE:
Pipeline and render pass formats must always align

---


### Rendering – Post-process Wiring

❌ WRONG:
Adding UI control without shader + serialization + runtime wiring

✅ CORRECT:
Update ALL layers: UI → component → renderer → shader → serialization

RULE:
Post-process features must be fully wired end-to-end

---


### Rendering – SSAO / Depth

❌ WRONG:
Using raw depth values for occlusion

✅ CORRECT:
Linearize depth or reconstruct view-space position

RULE:
Depth must be converted before any physical comparison

---


### Rendering – Shader ABI

❌ WRONG:
Changing struct layout without syncing GPU + CPU

✅ CORRECT:
Keep struct packing/order identical across CPU and shader

RULE:
Shader ABI must stay perfectly synchronized

---


### ECS – Component Persistence

❌ WRONG:
Adding component without updating clone/copy paths

✅ CORRECT:
Update clone, duplication, and runtime copy systems

RULE:
Components must exist in ALL ECS flows, not just serialization

---


### ECS – Serialization Completeness

❌ WRONG:
Adding feature without full save/load/version support

✅ CORRECT:
Update serializer, parser, and version gates together

RULE:
A feature is incomplete if it is not persisted

---


### ECS – Deferred Entity Identity

❌ WRONG:
Recording deferred entity placeholders that are indistinguishable from live registry entities and then replaying later commands against unresolved placeholder handles

✅ CORRECT:
Reserve a distinct placeholder generation for `CommandBuffer` entities and remap every deferred add/remove/destroy target during playback before touching the `Registry`

RULE:
Deferred ECS entities must use an unambiguous placeholder identity and must always be resolved before playback operations hit the live world

---


### ECS – Deferred Payload Lifetime

❌ WRONG:
Storing command-buffer component payloads as raw bytes and relocating them with `memcpy`

✅ CORRECT:
Store deferred component payloads with proper alignment and type-erased copy/move/destruct semantics during record, grow, playback, and clear paths

RULE:
Deferred ECS payload storage must preserve real C++ object lifetime semantics; raw byte copies are only valid for trivially copyable payloads

---


### ECS – Raw Component Reconstruction

❌ WRONG:
Overwriting a default-constructed ECS component slot with `memcpy` from type-erased data

✅ CORRECT:
Validate payload size, destroy the temporary default instance, and reconstruct the component through `ComponentInfo` copy construction

RULE:
Type-erased ECS add/copy paths must use component metadata for reconstruction and may not bypass C++ lifetime rules

---


### Architecture – Layering

❌ WRONG:
Fixing engine behavior from game code

✅ CORRECT:
Implement changes in proper engine module/layer

RULE:
Game layer must never patch engine internals

---


### Rendering – Multi-path Consistency

❌ WRONG:
Fixing renderer only in runtime OR editor path

✅ CORRECT:
Apply fixes to BOTH runtime and editor submission paths

RULE:
Renderer behavior must be consistent across all execution paths

---


### Physics – Grounded Logic

❌ WRONG:
Using only pre-move grounded state

✅ CORRECT:
Combine pre-move probe, sweep contacts, and post-move probe

RULE:
Grounded state must be stable across the full movement step

---


### Physics – Sweep Robustness

❌ WRONG:
Ignoring fraction-0 or near-touch contacts

✅ CORRECT:
Handle start-overlap and tolerance cases explicitly

RULE:
Sweeps must be robust to edge cases and overlaps

---


### Physics – Solver Order

❌ WRONG:
Resolving contacts before integration

✅ CORRECT:
Integrate → detect → resolve

RULE:
Collision pipeline order must be strictly enforced

---


### Physics – Character vs Rigidbody

❌ WRONG:
Letting physics system resolve character collisions

✅ CORRECT:
Character controller owns its collision logic

RULE:
Do not mix kinematic controller and rigidbody resolution

---


### Physics – Character Walkable Contract

❌ WRONG:
Driving grounding/slide from ad hoc rigidbody filters or one-off branches

✅ CORRECT:
Use one walkable predicate everywhere: world geometry + static + kinematic are walkable, dynamic is not

RULE:
Grounding, slope checks, and sweep-slide must share the same walkable-surface contract

---


### Physics – Slope Sign Robustness

❌ WRONG:
Using signed `dot(normal, up)` directly when contact normal orientation can flip

✅ CORRECT:
Use sign-robust slope evaluation (`abs(dot(normal, up))`) for walkability decisions

RULE:
Walkability checks must be invariant to normal sign conventions

---


### Physics – Overlap Recovery Stability

❌ WRONG:
Only depenetrating during movement sweeps and skipping recovery on near-zero-motion frames

✅ CORRECT:
Run dedicated overlap recovery before and after movement, even when requested displacement is tiny

RULE:
Embedded walkable overlaps must be resolved every frame before final grounded evaluation

---


### Physics – Support Touch Bypass Scope

❌ WRONG:
Letting fraction-0 tangential bypass treat every non-dynamic contact like floor support, so static or kinematic wall contacts can be ignored by the controller

✅ CORRECT:
Apply the tangential start-touch bypass only to walkable support contacts that satisfy the controller's slope contract; wall contacts must still block or slide

RULE:
Start-touch movement bypass is only for support surfaces, never for side-wall collision blocking

---


### Physics – Non-Support Overlap Recovery

❌ WRONG:
Restricting near-idle/start-overlap recovery to walkable support contacts only, leaving static/kinematic side penetrations unresolved when movement displacement is tiny

✅ CORRECT:
Keep vertical recovery for walkable support contacts, but also depenetrate non-support non-dynamic contacts along inverse contact normal so side-wall overlaps cannot persist

RULE:
Near-idle overlap recovery must clear both support and non-support static/kinematic penetrations without reintroducing dynamic-body anchoring

---


### Gameplay Input – Default Movement Bindings

❌ WRONG:
Binding duplicate keyboard movement inputs (for example both WASD and arrow keys) when the intended control scheme is WASD-only

✅ CORRECT:
Keep the default gameplay movement action map aligned to the intended scheme and remove redundant directional bindings at the shared action-map definition

RULE:
Gameplay movement bindings must stay centralized in the shared action map

---


### Scripting – Signed Movement Axes

❌ WRONG:
Driving scripted locomotion from positive-only action button checks or direct per-key branches that ignore the shared signed axis values

✅ CORRECT:
Consume `Input:Value(...)` for movement axes so forward/backward and left/right all flow through the existing shared action-map contract, including layout-safe key fallback

RULE:
Lua movement samples must read signed action axes instead of rebuilding one-direction button logic

RULE:
Character-controller keyboard movement bindings must be defined once in the runtime action map and should not include extra default keys beyond the approved scheme

---


### Scripting – Character Controller Ownership

❌ WRONG:
Driving a character-controller entity from Lua with `Transform:Translate(...)`, which teleports the transform after fixed-step gameplay and bypasses controller collision/gravity

✅ CORRECT:
Submit scripted move/jump intent into `CharacterControllerSystem` and keep the controller authoritative for fixed-step movement, collision response, and gravity

RULE:
Lua locomotion on controller-backed entities must use controller-intent bindings, not direct transform writes

RULE:
When scripted controller movement is refreshed from render-frame Lua, stale move input must fall back safely instead of sticking forever, and jump requests must stay latched until a fixed tick consumes them

RULE:
Controller-intent Lua bindings must not silently no-op when the controller component is missing; stage intent and apply it after script iteration (including safe component attach) so script intent reaches fixed-step controller code

---


### Gameplay Input – Fixed-Step Edge Latching

❌ WRONG:
Evaluating edge-triggered gameplay actions only inside fixed-step ticks, so short button presses are missed when no fixed update runs on the press frame

✅ CORRECT:
Sample gameplay input every render frame, latch `Pressed`/`Released` transitions, and consume those transient flags after the first fixed tick that reads them

RULE:
Edge-triggered gameplay actions must survive render/fixed timestep skew without retriggering across multiple fixed ticks in the same frame

---


### Physics – Skin Width Depenetration

❌ WRONG:
Resolving overlap with penetration depth only

✅ CORRECT:
Resolve by `penetration + skinWidth` (with small safety scale) and then re-sweep

RULE:
Depenetration must include contact offset to avoid immediate re-overlap jitter/sink

---


### Physics – Idle Slope Stability

❌ WRONG:
Resolving walkable support start-overlaps along full contact normal

✅ CORRECT:
Resolve walkable support overlaps with vertical-only depenetration to avoid injecting lateral downslope drift while standing idle

RULE:
Walkable overlap recovery for character support should be axis-vertical unless movement intent requires tangential slide

---


### Physics – Jump Vertical Integration

❌ WRONG:
Forcing airborne `velocity.y` with `min(velocity.y, negativeBias)` and applying full jump impulse in a single fixed tick

✅ CORRECT:
Preserve positive upward velocity (`max` against downward bias) and distribute jump impulse over a short fixed-step ramp window

RULE:
Jump integration must never clamp away upward takeoff velocity, and jump impulse blending must be deterministic per fixed step

---


### Rendering – Debug Views

❌ WRONG:
Sampling depth without proper layout transition

✅ CORRECT:
Transition to `SHADER_READ_ONLY_OPTIMAL` before sampling

RULE:
All debug resources must have valid layouts before use

---


### Rendering – Debug View Availability

❌ WRONG:
Hard-disabling debug view UI entries after a temporary fallback, without checking actual renderer resource availability

✅ CORRECT:
Gate each debug view menu entry by live renderer availability and only show `(Unavailable)` when the corresponding debug descriptor/resource is truly missing

RULE:
Debug UI availability must be derived from renderer capability/state, never from stale temporary hardcoded disables

---


### Editor – Parented Transform Composition In Edit Mode

❌ WRONG:
Updating dirty editor transforms with `world = local` and skipping parent hierarchy composition

✅ CORRECT:
In edit mode, evaluate transforms in hierarchy order and compose child world transforms as `parent.world * local` so local zero values stay parent-relative

RULE:
Editor-only transform refresh paths must preserve the same local-to-world parenting semantics as runtime `TransformSystem`

---


### Anti-Regression

❌ WRONG:
Reintroducing previously fixed behavior

✅ CORRECT:
Check this file before modifying related systems

RULE:
Known bugs must NEVER come back

---


### Editor/UI - Mesh Collision Toggle and Synthetic SubMesh Contract

WRONG:
Deriving hierarchy submesh children from material-slot counts and forcing users into Collider panel for basic collision on/off control

CORRECT:
Expose mesh-level collision activation in the Mesh inspector, and only show hierarchy submesh children when imported mesh metadata provides real submesh entries

RULE:
Hierarchy submesh rows must represent real mesh submeshes, not UI-authored slot counts; mesh collision participation should be directly controllable from the Mesh inspector without breaking collider lifetime invariants

---


### Editor/Physics - Material Slot Collision and Shadow Authoring Contract

WRONG:
Providing per-slot shadow control while leaving collisions entity-only, or storing slot collision UI state without applying it to mesh triangle query results

CORRECT:
Expose both `Enable Shadows` and `Enable Collisions` per material slot, persist slot collision flags in scene serialization, and enforce them in mesh-triangle collision query paths

RULE:
Material-slot collision toggles must be data-backed and query-enforced; inspector-only slot toggles without runtime query integration are a regression

---


### Editor/UI - Asset Browser Delete Action Parity

WRONG:
Adding item context-menu actions in only one Asset Browser rendering path (grid or list)

CORRECT:
Implement per-item context-menu actions, including delete, in both grid and list view code paths and share the same deletion/state-cleanup helper

RULE:
Any Asset Browser per-entry action must be added with list/grid parity and must clear stale selection/drag paths after destructive operations

---


### Editor/UI - Selected Entity Icon vs Transform Gizmo Contract

WRONG:
Drawing and hit-testing the selected entity world icon while edit-mode transform gizmo is active, creating a second marker that conflicts with gizmo interaction expectations

CORRECT:
Suppress selected-entity icon draw and icon hit-testing in edit mode so the transform gizmo is the only active manipulation marker for the current selection

RULE:
When transform gizmos are active for a selected entity, viewport world-icon overlays must not compete visually or interactively with that selected entity

---


### Editor/Gizmos - Off-Frustum Manipulation Visibility Contract

WRONG:
Running `ImGuizmo::Manipulate(...)` for a selected entity even when the gizmo pivot is outside camera clip range (or behind camera), which can produce camera-following/incorrect gizmo motion

CORRECT:
Project the selected gizmo pivot to clip space first and only allow gizmo pre-drag/manipulation when the pivot has valid clip visibility

RULE:
Transform gizmo interaction must be visibility-gated; off-frustum selected pivots must not drive active gizmo manipulation state

---


### Editor/Gizmos - Viewport Projection Consistency Contract

WRONG:
Letting the viewport panel resize, scale, or UV-crop the offscreen image without refreshing the editor camera aspect and full render rectangle used by ImGuizmo, or visibility-testing with a projection variant different from the one used for gizmo drawing.

CORRECT:
Refresh the editor camera aspect from the active offscreen render size before building gizmo matrices, pass ImGuizmo the full virtual render rectangle when the visible image is cropped, and use the same overlay projection copy for both visibility gating and `ImGuizmo::Manipulate(...)`.

RULE:
Viewport gizmo draw, hit-test, and visibility math must share one current camera/projection/render-rect state; do not let viewport scaling, resize, or cropped UV display paths feed stale or mismatched projection rectangles into ImGuizmo.

---


### Scene/Animation - Skinning Matrix Order + Quaternion Normalization Contract

❌ WRONG:
Sampling rotations without explicit normalization, mixing local/global pose spaces, or computing skinning matrices as `inverseBind * global`.

✅ CORRECT:
For each bone, sample local TRS at time `t` (T/S lerp, quaternion SLERP + normalization), compose local matrix as `T * R * S`, resolve globals via hierarchy (`global[parent] * local[bone]` with parent resolved before child), then compute final palette as `global * inverseBind`.

RULE:
Skeletal deformation evaluation must preserve strict local->global->final sequencing and normalized quaternion interpolation/composition to prevent unstable rotations and exploding meshes.

---


### Scene/Animation - Import Scale Must Propagate Through Skeletal Translation Space

❌ WRONG:
Applying mesh import scale only to vertex positions while leaving skeleton bind translations, inverse-bind translation terms, or animation position keys in source-space units.

✅ CORRECT:
When importing skinned meshes and clips, apply the same mesh import scale to every skeletal translation-space payload that participates in runtime pose reconstruction: bind-local translations, inverse-bind translation terms, and animation position keys.

RULE:
Skeletal import scale is a translation-space contract, not a mesh-only contract; all bind and animation translation data must stay in the same scaled space as the rendered mesh.

---


### Build/CMake - ImGuizmo FetchContent Source Layout Contract

❌ WRONG:
Referencing `ImGuizmo.cpp` directly under `${imguizmo_SOURCE_DIR}` even though upstream now places sources under the `src/` subdirectory.

✅ CORRECT:
Reference ImGuizmo compilation units and include directories from `${imguizmo_SOURCE_DIR}/src` when integrating with `FetchContent`.

RULE:
When pinning external dependencies by branch or moving tags, verify current repository layout before hardcoding source/include paths in CMake targets.

---


### Editor/Terrain - Brush Preview Raycast Cost Contract

WRONG:
Driving terrain or foliage brush preview hover feedback through per-frame terrain queries that rebuild chunk height bounds and brute-force-test every triangle in intersected chunks.

CORRECT:
Treat brush preview as a lightweight hover query. Intersect terrain bounds once, traverse only the heightfield cells crossed by the ray, and reserve exact chunk height scans for explicit debug visualization.

RULE:
Terrain and foliage brush previews must not perform chunk-wide height or triangle scans every frame; preview query cost should scale with the ray path, not total terrain density.

---


### Editor/Scene - Foliage Static-Mesh Brush Projection Contract

WRONG:
Using surface-ray projection only for single foliage placement and generating paint-stroke candidates in world XZ with downward rays, which causes static-mesh brush strokes to miss intended mesh surfaces and collapse onto terrain hits.

CORRECT:
When the foliage hover hit is a static mesh, keep brush projection in surface-ray mode for the stroke and distribute paint candidates in the hit surface tangent plane before raycasting along the pick direction.

RULE:
Static-mesh foliage paint must not rely on terrain-style world-XZ/downward projection. Surface-agnostic foliage strokes need surface-aligned candidate offsets for static-mesh hits.

---


### Editor/Foliage - Recoverable Terrain Owner Contract

WRONG:
Treating foliage ownership as `TerrainComponent`-only and ignoring mesh-only `TerrainPatch` entities that can be recovered into valid terrain authoring state, which leaves the foliage panel blocked even though the scene already has a usable terrain root.

CORRECT:
Resolve foliage owners from any recoverable terrain-owned entity, including mesh-only `TerrainPatch` records that `TryGetOrRecoverTerrainComponent(...)` can promote before drawing or painting foliage.

RULE:
Foliage tooling must key off recoverable terrain ownership, not just preexisting `TerrainComponent` presence.

---


### Editor/Foliage - Mesh Terrain Foliage Owner Contract

WRONG:
Keeping the foliage tool terrain-patch-only, which blocks custom imported mesh terrains from hosting foliage even though the mesh is the actual authored surface in the scene.

CORRECT:
Allow the foliage tool to attach its foliage storage to a selected mesh surface with a transform, while keeping terrain editing reserved for real terrain patches.

RULE:
Mesh terrain and terrain editing are separate concerns. Foliage authoring must accept mesh-backed owners without reclassifying them as terrain-authoring surfaces.






### Foliage Culling - Cell Key Construction Contract

WRONG:
Building `FoliageCellKey` candidates with partial aggregate initialization (`{x, z}`) for a `{x, y, z}` key type, which silently writes `z` into `y` and leaves `z=0`.

CORRECT:
Always initialize foliage cell keys with explicit `{x, y, z}` values and keep `y=0` for terrain foliage cells.

RULE:
When spatial lookup keys are aggregate structs, never rely on positional shorthand that can misalign axes; explicit axis assignment is required for hot-path culling keys.

---

### Runtime/ProceduralGrass - Render Submission Must Actually Submit to Renderer

WRONG:
`RenderProceduralGrass` only counted instances and updated stats without calling `renderer.SubmitGrassBatch()`. Procedural grass tiles were generated correctly but never submitted for rendering.

CORRECT:
`RenderProceduralGrass` must resolve the foliage type's mesh handle, get the cached mesh view, build a `GrassRenderBatchDesc` for each visible tile with instances, and call `renderer.SubmitGrassBatch(batch)` before `DrawSubmittedGrassBatches()` is invoked.

RULE:
Any render function that prepares draw data must actually submit it to the renderer. Counting/stats-only render functions are stubs and will produce invisible results.

---

### SceneSerializer/Foliage - New FoliageRenderType Values Must Be Added to the TFT Deserializer Switch

WRONG:
Adding `ProceduralGrass` (2) to the `FoliageRenderType` enum but not adding it to the TFT block deserializer switch statement. Scenes saved with `renderType=2` fail to load with `SceneSerializerError::InvalidFormat` because the switch only accepts `Mesh` (0) and `Grass` (1).

CORRECT:
When adding a new `FoliageRenderType` value, add it to the TFT deserializer switch AND update the `castShadows` default condition if needed. Also initialize any runtime data (like density maps) that the new type depends on in the post-processing section.

RULE:
Every `FoliageRenderType` value must have a corresponding case in the TFT serialization switch. Adding an enum value without updating the deserializer will silently corrupt scene load for any saved scene containing the new type.

---

### SceneSerializer/Foliage - Density Maps Must Be Initialized After Load for Procedural Grass

WRONG:
Loading a procedural grass type from a scene file leaves `proceduralDensityMaps` empty because density maps are not serialized. `UpdateProceduralGrassTiles` skips tile generation when the density map is empty, resulting in no grass appearing after scene load.

CORRECT:
In the post-processing section after loading all foliage types, initialize density maps to full density (all 1.0f) for any `ProceduralGrass` type that doesn't have an existing density map. This ensures grass appears everywhere on load, matching the "paint to erase" workflow.

RULE:
Runtime-generated data that is required for a feature to function must be initialized after deserialization, either by serializing it or by generating sensible defaults.

---

### Scene/Foliage - AABB-Frustum Test Must Use p-Vertex, Not Only Max Corner

WRONG:
Testing only `tileBounds.max` (the max-corner of the AABB) against each frustum plane in `UpdateProceduralGrassTiles`. With default `maxHeight = 100000`, the max corner's Y value is always above the top frustum plane, causing `d < 0` and marking every tile invisible. No tiles pass the frustum test, so no procedural grass is generated or rendered.

CORRECT:
For each frustum plane, select the p-vertex (the corner most inside the plane's positive half-space) based on the plane normal sign:
- `px = normal.x > 0 ? bounds.max.x : bounds.min.x`
- `py = normal.y > 0 ? bounds.max.y : bounds.min.y`
- `pz = normal.z > 0 ? bounds.max.z : bounds.min.z`

This gives a conservative AABB-frustum intersection that won't falsely cull visible tiles with extreme `minHeight`/`maxHeight` values.

RULE:
AABB-frustum tests must use the p-vertex (positive vertex per plane) to avoid false culling. Always testing only one corner (especially the max corner) is incorrect for AABBs where any extent can be arbitrarily large.
---

### Scene/JobSystem - Frame-Scoped Job Pool Contract For Procedural Grass

WRONG:
Scheduling procedural grass tile jobs as cross-frame background work while the runtime/editor resets `JobSystem` pool allocation every frame. Deferred jobs can outlive their pool frame and become invalid when new submissions reuse pool slots.

CORRECT:
Keep procedural grass generation worker-threaded but frame-scoped: submit a budgeted set of tile jobs, wait for completion in-frame, queue CPU results, and apply a separate main-thread tile-upload budget with revision checks.

RULE:
Systems using `Genesis::Jobs::JobSystem` must honor pool lifetime semantics. If `ResetPool()` is called each frame, submitted jobs must complete before frame end; cross-frame deferral must use owned result queues, not live JobSystem work items.
---

### Rendering/ProceduralGrass - Compute Descriptor Set Index Contract

WRONG:
Declaring procedural grass compute shader storage/sampler bindings at set = 1 while renderer allocates and binds only one compute descriptor set at set  . Compute dispatch runs without valid bound resources, leaving generated instance/counter/indirect outputs at zero.

CORRECT:
Keep procedural grass compute shader descriptor bindings aligned with renderer pipeline layout: if renderer binds one descriptor set, shader resources must use set = 0.

RULE:
For every compute path, shader descriptor set indices must exactly match the pipeline layout set order created and bound on CPU side; a set-index mismatch is a silent data-path break.


### Runtime/Editor/Foliage - HISM Instance Transform Space Contract

WRONG:
Submitting HISM foliage instance matrices in terrain-local space directly to renderer instance buffers. Grass/procedural paths consumed world-space matrices, so terrain transforms (especially non-uniform scale/rotation) produced stretched/exploded foliage.

CORRECT:
Compose HISM instance matrices to world space at submission aggregation time (`terrainWorld * localInstance`) in both runtime and editor paths before uploading/binding instance buffers.

RULE:
All renderer-consumed foliage instance buffers must use world-space transforms, and runtime/editor HISM/procedural submission paths must agree on transform space.

---

### Rendering/HISM - Instance-Buffer Draw Parameters Must Use Absolute Material Indices And Preserve Grass Flags

WRONG:
Packing HISM/procedural instance-batch `GpuDrawParameters.materialIndex` as a batch-local index while uploading the batch material records into a high absolute draw-parameter range, and force-setting `grassRenderEnabled = 1` for every instance-buffer batch. This makes tree foliage sample unrelated materials and incorrectly execute grass-only shading overrides.

CORRECT:
When preparing instance-buffer HISM/procedural batches, write absolute SSBO indices that match the upload base offset, and preserve the authored `grassRenderEnabled` flag per batch so non-grass foliage keeps normal foliage material behavior.

RULE:
Any renderer path that uploads transforms/materials/draw-parameters into subranges of shared SSBOs must store absolute cross-buffer indices, not batch-local offsets. Grass-only shading flags must never be force-enabled for generic HISM foliage.

---

### Rendering/HISM - SubmitFoliageHismDraw Must Ensure Stride Pipeline Existence

WRONG:
`SubmitFoliageHismDraw` never calls `Ensure*StridePipeline` for meshes with non-standard vertex stride, unlike `SubmitBindlessMeshDraw`. The `resolveBatchState` lambda inside `DrawSubmittedGrassBatches` only looks up existing stride pipelines without creating them. When no regular mesh with the same stride has been drawn first, the wrong default stride-48 pipeline is used, corrupting foliage vertex rendering.

CORRECT:
Call all applicable `Ensure*StridePipeline` variants from `SubmitFoliageHismDraw` after the mesh becomes resident, matching the pattern in `SubmitBindlessMeshDraw`. This ensures the correct stride-specific pipeline exists before `resolveBatchState` looks it up.

RULE:
Every render submission path that consumes meshes with potentially non-standard vertex strides must call the stride pipeline Ensure functions. Lookup-only in resolve/sort seams is insufficient when no regular mesh submission has triggered pipeline creation first.

---

### Runtime/Foliage - Resolved Material State Must Not Be Permanently Valid on Failure

WRONG:
Setting `resolvedState.valid = true` unconditionally in the HISM resolved state build (MainLoop.cpp:2932), even when `TryResolveSubmissionMaterial` returns false for some submeshes. Once valid=true, the stale check (which compares AssetIDs that don't change between frames) never triggers again. Submissions with `hasResolvedMaterial=false` are silently dropped by `PrepareVisibleFoliageSubmissions` forever, even after the material textures finish loading on subsequent frames.

CORRECT:
Only set `resolvedState.valid = true` after verifying that all submesh materials resolved successfully. If any submesh material failed, leave valid=false so the stale check forces re-resolution on the next frame. This lets material resolution naturally retry until all assets are loaded.

RULE:
Cached resolved render state must not be marked permanently valid when sub-components of that state failed to resolve. Partial resolution failure must leave the cache invalid so that the resolution path naturally retries on subsequent frames until all dependencies are ready.

---

### Runtime/Editor/Foliage - Per-SubMesh Material Slot Mapping Must Prefer Authored Per-SubMesh Slots

WRONG:
Always prioritizing imported mesh `materialIndex` when selecting foliage submesh material slots. If imported slot metadata is degenerate or shared across many submeshes, assigning one foliage slot can appear to override all rendered submeshes (including procedural grass paths).

CORRECT:
When foliage authoring provides per-submesh material slots (slot array sized for the submesh count), resolve by `subMeshIndex` first, then fall back to imported `materialIndex`, then to plain submesh-index fallback.

RULE:
Foliage material slot resolution must honor authored per-submesh assignments first. Imported slot metadata is a fallback contract, not an override of explicit per-submesh slot authoring.


---

### Rendering/Grass - Two-Sided Visibility Must Also Use Two-Sided Lighting

WRONG:
Relying on no-cull/two-sided material visibility for grass blades while still shading them with one-sided Lambert/BRDF normals. Backfaces render, but their lighting remains dark or harsh because the shader evaluates only the authored front normal.

CORRECT:
Grass draw paths must carry a grass/two-sided-lighting signal into both forward and deferred lighting. Back-facing grass normals should be oriented toward the viewer for shading, and diffuse response should use a softened two-sided/wrapped N.L term while non-grass materials keep normal one-sided lighting.

RULE:
Two-sided grass rendering is a visibility plus lighting contract. Any grass path that disables culling must also preserve or reconstruct enough metadata for grass-specific two-sided lighting in the final lighting pass.

---

### Rendering/Materials - Two-Sided Authoring Must Persist And Reach Lighting

WRONG:
Exposing or relying on a two-sided material checkbox without a persistent `MaterialComponent` field and without carrying that state into GPU material data. The UI can disappear or old `.gmat` keys like `twoSidedLighting` can be ignored, leaving grass/backfaces dark even though the user authored the material as two-sided.

CORRECT:
Persist material two-sided state in `.gmat`, load legacy `twoSidedLighting` as an alias, show the checkbox in the material editor, and encode the state in the GPU material flags used by forward and deferred lighting.

RULE:
Two-sided material authoring is an end-to-end contract: UI, source asset, runtime draw packet, GPU material ABI, and lighting shaders must all agree on the same flag.

---

### Editor/Flow Graph - Inline Value Widgets Must Stay Screen-Space Owned

WRONG:
Scaling Flow Graph node card metrics, labels, sockets, wire thickness, and inline default-value widgets by graph zoom, while a full-canvas `InvisibleButton` also owns left-click input. This makes values drift or escape the card at non-1.0 zoom and prevents checkboxes/drag fields from receiving clicks.

CORRECT:
Store only node positions in graph space. Project the node top-left through pan/zoom, then lay out readable text from fixed font metrics while allowing the card chrome/row spacing to ease down below 100% zoom with a usability floor. Let the canvas coverage item overlap child widgets and avoid left-click ownership; gate graph click behavior behind hovered/active inline widgets.

RULE:
Flow Graph zoom must not scale labels or value text into unreadability. Inline node UI must own its own mouse interactions before node, pin, or canvas hit tests run, and far-zoom node values must be read-only overview text instead of live controls.

---

### Scene/Flow Script - Component Integration Must Cover Persistence And Runtime Copies

WRONG:
Adding `VisualScriptComponent` authoring and runtime execution paths without also adding the component to scene serialization, undo/restore snapshots, prefab placement copies, and Play-start graph reload. Entities can appear to have a Flow Script in the editor but enter Play with no executable graph after save/load or copy paths.

CORRECT:
Treat Flow Script as a full ECS component contract: persist asset id/path only, clear stale cached graph data on editor copies, reload `.gscript` files on Play start, convert editor-authored rotation degrees to engine radians at the runtime boundary, mark transforms dirty after graph-driven transform writes, and preserve the component in scene, undo, duplicate, prefab, and runtime registry clone paths.

RULE:
New ECS components that affect runtime behavior must be wired through serialization, editor copy/undo paths, prefab placement, and Play-mode runtime cloning together. Cached runtime payloads must be rebuilt at Play start from the authoritative asset reference, editor-facing units must be converted at runtime boundaries, and script-driven transform writes must invalidate transform matrices before rendering.
