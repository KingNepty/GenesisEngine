# Genesis Engine — Development Roadmap

> Version: 1.0.0  
> Last Updated: 2026-02-28

---

## Core Principle: Linear Architecture Evolution

Every phase builds **strictly** on the previous one. No phase requires future work to compile and run. Every checkpoint produces a working, testable artifact.

---

## Phase 0: Foundation Setup - DONE
**Goal:** Build system, project structure, and tooling are fully operational.

| Step | Task | Deliverable | Depends On |
|------|------|-------------|------------|
| 0.1 | Root CMakeLists.txt + cmake/ infrastructure | Project configures and generates | — |
| 0.2 | Engine/Core/CMakeLists.txt (empty lib) | Genesis::Core target exists | 0.1 |
| 0.3 | All module CMakeLists.txt (empty libs) | All Genesis:: targets link | 0.2 |
| 0.4 | Sandbox CMakeLists.txt + Main.cpp (hello world) | Sandbox.exe prints + returns 0 | 0.3 |
| 0.5 | `.cursorrules`, `.clang-format`, `.clang-tidy` | Tooling configured | 0.1 |
| 0.6 | `.gitignore`, initial git commit | Version control established | 0.5 |

**Validation:** `cmake --build build --target Sandbox` succeeds. Hello world runs.

---

## Phase 1: Core Types & Memory - DONE
**Goal:** Foundation types and allocators that every other system will use.

| Step | Task | Deliverable | Depends On |
|------|------|-------------|------------|
| 1.1 | `Types.h` — u8..u64, f32, f64, usize, isize | Type aliases available | Phase 0 |
| 1.2 | `Assert.h` — GEN_ASSERT, GEN_VERIFY, GEN_FATAL | Debug assertions working | 1.1 |
| 1.3 | `Result.h` — Result<T,E> type | Error handling pattern | 1.1 |
| 1.4 | `Allocator.h` — Base allocator interface | Allocator abstraction | 1.1 |
| 1.5 | `LinearAllocator.h/.cpp` | Bump allocator tested | 1.4 |
| 1.6 | `StackAllocator.h/.cpp` | LIFO allocator tested | 1.4 |
| 1.7 | `PoolAllocator.h/.cpp` | Fixed-size pool tested | 1.4 |
| 1.8 | `FrameAllocator.h/.cpp` (double-buffered linear) | Frame temp allocator tested | 1.5 |
| 1.9 | `SystemAllocator.h/.cpp` (wraps mimalloc/malloc) | Debug-tracked system alloc | 1.4 |

**Validation:** Unit tests for each allocator. Leak detection works in debug.

---

## Phase 2: Core Containers & Utilities - DONE
**Goal:** Engine's own data structures, all allocator-aware.

| Step | Task | Deliverable | Depends On |
|------|------|-------------|------------|
| 2.1 | `Array<T>` — dynamic array (allocator-aware) | Replace std::vector usage | Phase 1 |
| 2.2 | `FixedArray<T,N>` — stack-allocated array | Fixed-capacity container | 1.1 |
| 2.3 | `Span<T>` — non-owning view | Array parameter type | 1.1 |
| 2.4 | `HashMap<K,V>` — open-addressing hash map | Replace std::unordered_map | 1.4 |
| 2.5 | `SparseSet<T>` — dense+sparse array | ECS prep | 1.4 |
| 2.6 | `RingBuffer<T>` — circular buffer | Event queue prep | 1.4 |
| 2.7 | `StringView` — non-owning string slice | String parameter type | 1.1 |
| 2.8 | `StringId` — hashed string (FNV-1a or xxHash) | Fast string comparison | 2.7 |
| 2.9 | `String` — owning, allocator-aware string | Engine string type | 1.4, 2.7 |

**Validation:** Unit tests for each container. Performance benchmarks vs std equivalents.

---

## Phase 3: Logging & Math - DONE
**Goal:** Diagnostic output and mathematical primitives.

| Step | Task | Deliverable | Depends On |
|------|------|-------------|------------|
| 3.1 | `Log.h/.cpp` — category-based, severity-filtered | GEN_LOG_* macros working | Phase 2 |
| 3.2 | `Vec2.h`, `Vec3.h`, `Vec4.h` | 2D/3D/4D vectors (SIMD) | Phase 1 |
| 3.3 | `Mat4x4.h` (column-major) | 4x4 matrix (SIMD) | 3.2 |
| 3.4 | `Quat.h` — quaternion | Rotation representation | 3.2 |
| 3.5 | `MathCommon.h` — AlignUp, IsPowerOfTwo, Lerp, etc. | Math utilities | 1.1 |
| 3.6 | `AABB.h`, `Frustum.h`, `Ray.h`, `Plane.h` | Geometric primitives | 3.2 |

**Validation:** Math correctness tests. SIMD vs scalar benchmark. Log output visible.

---

## Phase 4: Platform Abstraction - DONE
**Goal:** OS-independent window, input, file I/O, timer, and threading.

| Step | Task | Deliverable | Depends On |
|------|------|-------------|------------|
| 4.1 | `Timer.h/.cpp` — high-precision clock | DeltaTime working | Phase 1 |
| 4.2 | `Threading.h/.cpp` — thread, mutex, atomics | Thread primitives | Phase 1 |
| 4.3 | `FileSystem.h/.cpp` — sync read/write/exists | File operations | Phase 2 |
| 4.4 | `Window.h/.cpp` — window creation (SDL3,Win32 or GLFW) | Window opens on screen | Phase 1 |
| 4.5 | `Input.h/.cpp` — keyboard/mouse polling + events | Input state readable | 4.4 |
| 4.6 | `Platform.h/.cpp` — facade composing 4.1-4.5 | Single Platform object | 4.1-4.5 |

**Validation:** Sandbox opens window. Input events logged. Timer measures frame time.

---

## Phase 5: Job System - DONE
**Goal:** Multi-threaded work execution.

| Step | Task | Deliverable | Depends On |
|------|------|-------------|------------|
| 5.1 | `Job.h` — Job struct (64 bytes, cache-line) | Job definition | Phase 1 |
| 5.2 | `WorkStealingQueue.h/.cpp` — lock-free deque | Per-worker queue | 4.2 |
| 5.3 | `Counter.h` — AtomicCounter | Job completion tracking | 4.2 |
| 5.4 | `WorkerThread.h/.cpp` — worker loop | Workers execute jobs | 5.2, 5.3 |
| 5.5 | `JobSystem.h/.cpp` — init, submit, wait | Full job system API | 5.1-5.4 |
| 5.6 | `ParallelFor.h/.cpp` — range splitting | Parallel iteration | 5.5 |

**Validation:** ParallelFor over 1M elements. Correctness + speedup measured.

---

## Phase 6: Vulkan Bootstrap - DONE
**Goal:** Vulkan device, swapchain, and basic rendering.

| Step | Task | Deliverable | Depends On |
|------|------|-------------|------------|
| 6.1 | `VulkanDevice.h/.cpp` — instance, device, queues | Vulkan initialized | Phase 4 |
| 6.2 | `VulkanSwapchain.h/.cpp` — swapchain, image views | Swapchain created | 6.1, 4.4 |
| 6.3 | `VulkanSync.h/.cpp` — fences, semaphores | Frame sync objects | 6.1 |
| 6.4 | `VulkanCommands.h/.cpp` — cmd pool/buffer | Command recording | 6.1 |
| 6.5 | `VulkanMemory.h/.cpp` — VMA init, buffer/image | GPU memory management | 6.1 |
| 6.6 | Clear-screen render loop | Window clears to color | 6.1-6.5 |
| 6.7 | `Renderer.h/.cpp` — public API (Init, BeginFrame, EndFrame, Present) | RHI facade | 6.1-6.6 |

**Validation:** Sandbox shows a colored window. No validation layer errors.

---

## Phase 7: Shader & Pipeline System - DONE
**Goal:** Load shaders, create pipelines, draw a triangle.

| Step | Task | Deliverable | Depends On |
|------|------|-------------|------------|
| 7.1 | SPIR-V shader loading | Shader modules created | Phase 6 |
| 7.2 | SPIRV-Reflect integration | Reflection data extracted | 7.1 |
| 7.3 | Pipeline layout auto-generation | Layouts from reflection | 7.2 |
| 7.4 | `VulkanPipeline.h/.cpp` — PSO creation + cache | Pipeline hash cache | 7.3 |
| 7.5 | Vertex buffer creation + upload | Triangle vertex data on GPU | 6.5 |
| 7.6 | Draw a hardcoded triangle | Triangle rendered to screen | 7.1-7.5 |

**Validation:** Colored triangle on screen. Pipeline cache works across runs.

---

## Phase 8: Descriptor System & Bindless - DONE
**Goal:** Bindless descriptor management.

| Step | Task | Deliverable | Depends On |
|------|------|-------------|------------|
| 8.1 | `VulkanDescriptors.h/.cpp` — pool, set, layout | Descriptor management | Phase 7 |
| 8.2 | Bindless texture array | All textures in one set | 8.1 |
| 8.3 | Transform SSBO | Entity matrices on GPU | 8.1 |
| 8.4 | Material SSBO | Material data on GPU | 8.1 |
| 8.5 | Push constants for per-draw data | Draw with material index | 8.1-8.4 |
| 8.6 | Draw textured mesh with bindless | Textured quad on screen | 8.1-8.5 |

**Validation:** Textured mesh with multiple materials. One descriptor bind per frame.

---

## Phase 9: Frame Graph - DONE
**Goal:** Declarative render pass management.

| Step | Task | Deliverable | Depends On | Status |
|------|------|-------------|------------|--------|
| 9.1 | `FrameGraphBuilder.h/.cpp` — pass/resource declaration | Passes declared | Phase 8 | ✅ Done |
| 9.2 | Graph compilation — topological sort + barrier insertion | Execution order computed | 9.1 | ✅ Done |
| 9.3 | `FrameGraphExecutor` (integrated in FrameGraph.cpp) — execute compiled graph | Passes recorded + submitted | 9.2 | ✅ Done |
| 9.4 | Transient resource management | Memory aliasing works | 9.2 | ✅ Done |
| 9.5 | Migrate hardcoded rendering to frame graph | Same visual, declarative backend | 9.1-9.4 | ✅ Done |

**Validation:** Same triangle/mesh rendered via frame graph. Barriers auto-inserted.

---

## Phase 10: ECS Core ✅
**Goal:** Entity-component-system with archetype storage.

| Step | Task | Deliverable | Depends On | Status |
|------|------|-------------|------------|--------|
| 10.1 | `Entity.h` — generational index | Entity creation/destruction | Phase 2 | DONE |
| 10.2 | `Archetype.h/.cpp` — SoA chunk storage | Component storage | 10.1 | DONE |
| 10.3 | `Registry.h/.cpp` — entity + component management | Add/remove/get components | 10.2 | DONE |
| 10.4 | `Query.h` — type-safe component queries | ForEach iteration | 10.3 | DONE |
| 10.5 | `CommandBuffer.h/.cpp` — deferred structural changes | Thread-safe mutations | 10.3 | DONE |
| 10.6 | `System.h` — system base with access declarations | Read/Write declarations | 10.4 | DONE |
| 10.7 | `SystemScheduler.h/.cpp` — dependency graph + parallel exec | Auto-parallel systems | 10.6, Phase 5 | DONE |

**Validation:** 100K entities, 3 systems, parallel execution. No data races. ✅

---

## Phase 11: Runtime & Main Loop ✅
**Goal:** Engine startup, main loop, clean shutdown.

| Step | Task | Deliverable | Depends On | Status |
|------|------|-------------|------------|--------|
| 11.1 | `EngineConfig.h/.cpp` — config loading | Startup config | Phase 3 | ✅ Done |
| 11.2 | `EngineContext.h` — system container | All systems owned | All prior | ✅ Done |
| 11.3 | `MainLoop.h/.cpp` — fixed + variable timestep | Main loop running | 11.2 | ✅ Done |
| 11.4 | `ModuleManager.h/.cpp` — init/shutdown ordering | Clean lifecycle | 11.2 | ✅ Done |
| 11.5 | Render prep system — ECS → RenderList bridge | Data flows ECS→Renderer | 10.4, Phase 9 | ✅ Done |
| 11.5a | `Camera.h/.cpp` — projection, view matrix, frustum extraction | Camera data type | Phase 3 | ✅ Reimplemented |
| 11.5b | `CameraComponent` + `CameraSystem` — ECS camera, active camera query | Camera as entity | 11.5a, Phase 10 | ✅ Reimplemented |
| 11.5c | `FlyCamera.h/.cpp` — debug fly camera (WASD + mouse) | Scene navigation | 11.5a, 4.5 | ✅ Reimplemented |
| 11.5d | Render prep reads active camera → sets view/proj on RenderList | Camera drives rendering | 11.5b, 11.5 | ✅ Reimplemented |
| 11.6 | Sandbox uses EngineContext API | Game separated from engine | 11.1-11.5d | ✅ Done |
| 11.7 | `ImGuiBackend.h/.cpp` — ImGui (docking) init, Vulkan backend, Frame Graph pass | Debug UI renders | 11.3, Phase 9 | ✅ Done |
| 11.8 | Debug overlay — FPS, memory stats, ECS stats, log viewer | Live diagnostics | 11.7 | ✅ Done |

**Validation:** Full startup → loop → shutdown cycle. No leaks. Clean exit. ✅

---

## Phase 12: Asset System - DONE
**Goal:** Async asset loading with handles. Offline import pipeline.

| Step | Task | Deliverable | Depends On |
|------|------|-------------|------------|
| 12.1 | `AssetHandle<T>` — generational type-safe handle | Handle type defined | Phase 2 |
| 12.2 | `AssetRegistry.h/.cpp` — asset catalog + state tracking | Assets registered + tracked | 12.1 |
| 12.3 | `AssetLoader.h/.cpp` — async loading via JobSystem | Assets load from disk | 12.2, Phase 5 |
| 12.4 | Binary asset format (`.gena`) — header + blob layout | Runtime format spec defined | 12.3 |
| 12.5 | `.gena` reader — mesh + texture runtime loading | Fast binary loading | 12.4 |
| 12.6 | `GenesisImporter` tool — Assimp + stb_image → `.gena` | Offline conversion pipeline | 12.4 |
| 12.7 | Mesh + texture loading through asset system | Meshes/textures via handles | 12.5, 12.6 |

**Dependencies:**
- **stb_image** (header-only) — used by GenesisImporter for texture import
- **Assimp** — used by GenesisImporter only (NOT linked into engine runtime)

**Validation:** Import .gltf + .png → .gena via tool. Load .gena at runtime. Handle state transitions correct.

---

## Phase 13: Scene System - DONE
**Goal:** Scene serialization, entity hierarchy, and scene management.

| Step | Task | Deliverable | Depends On |
|------|------|-------------|------------|
| 13.1 | `GuidComponent` + `GuidRegistry` — persistent entity identity | Entities have stable IDs | Phase 10, Phase 2 |
| 13.2 | `HierarchyComponent` — parent/child relationships | Entity parenting works | Phase 10 |
| 13.3 | `TransformSystem` — propagate local → world transforms through hierarchy | Hierarchy transforms correct | 13.2 |
| 13.4 | Scene serialization — save scene to `.gena` (entities + components) | Scenes save to disk | 13.1, Phase 12 |
| 13.5 | Scene deserialization — load scene from `.gena`, recreate entities | Scenes load from disk | 13.4 |
| 13.6 | `SceneManager` — load, unload, switch scenes | Multiple scenes supported | 13.5 |

**Validation:** Create scene with entities. Save. Reload. All entities, components, hierarchy, GUIDs restored correctly.

---

## Phase 14: Primitives & Default Scene - DONE
**Goal:** Procedural mesh primitives and a default startup scene. Every subsequent phase has something visible to work with.

| Step | Task | Deliverable | Depends On |
|------|------|-------------|------------|
| 14.1 | `MeshPrimitives.h/.cpp` — procedural vertex/index generation | Primitive factory functions | Phase 7 |
| 14.2 | Cube primitive — positions, normals, UVs, tangents | `MeshPrimitives::CreateCube()` | 14.1 |
| 14.3 | Plane primitive — configurable subdivisions | `MeshPrimitives::CreatePlane()` | 14.1 |
| 14.4 | Sphere primitive — UV sphere with configurable segments | `MeshPrimitives::CreateSphere()` | 14.1 |
| 14.5 | Cylinder primitive — configurable segments and caps | `MeshPrimitives::CreateCylinder()` | 14.1 |
| 14.6 | Cone primitive | `MeshPrimitives::CreateCone()` | 14.1 |
| 14.7 | Register primitives as built-in engine assets | Primitives available via AssetHandle<Mesh> | 14.2-14.6, Phase 12 |
| 14.8 | Default scene — camera + directional light + cube on plane + grid | Engine boots into visible scene | 14.7, 11.5b, Phase 13 |
| 14.9 | Default scene saved as `.gscene` — startup scene configurable | Engine loads saved default scene | 14.8 |

**Validation:** Engine starts. Camera looks at a lit cube on a plane. Grid visible. Fly camera navigates. Scene saves and reloads correctly.

---

## Phase 15: Shadows - DONE
**Goal:** Shadow mapping for directional, point, and spot lights. Essential for editor scene readability.

| Step | Task | Deliverable | Depends On |
|------|------|-------------|------------|
| 15.1 | Shadow map atlas — shared depth texture for all shadow casters | Shadow atlas allocated | Phase 9 |
| 15.2 | Directional light shadows — Cascaded Shadow Maps (CSM) | Directional shadows render | 15.1 |
| 15.3 | Shadow pass in Frame Graph — depth-only render for shadow casters | Shadows integrated in pipeline | 15.2, Phase 9 |
| 15.4 | PCF / shadow filtering — soft shadow edges | Shadows not aliased | 15.3 |
| 15.5 | Spot light shadows — single frustum shadow map | Spot shadows render | 15.1 |
| 15.6 | Point light shadows — cubemap or dual-paraboloid | Omnidirectional shadows | 15.1 |
| 15.7 | Shadow debug view (ImGui) — visualize shadow cascades and atlas | Debug shadow issues | 15.2, 11.7 |

**Validation:** Default scene cube casts shadow on plane. Directional + point + spot lights all cast shadows. Cascade splits visible in debug view.

---

## Phase 16: Editor Core - DONE
**Goal:** Scene editor with play/stop mode. All editor UI built with ImGui (dockable version) 

| Step | Task | Deliverable | Depends On | Status |
|------|------|-------------|------------|--------|
| 16.1 | Editor application — separate executable from Sandbox | Editor.exe runs standalone | Phase 11 | Done |
| 16.2 | ImGui docking layout — viewport, hierarchy, inspector, console panels | Persistent dockable layout | 16.1, 11.7 (ImGui) | Done |
| 16.3 | Scene hierarchy panel (ImGui) — entity tree, create/delete/reparent | Entity tree view | Phase 13, 16.2 | Done |
| 16.4 | Inspector panel (ImGui) — component editing, property drawers | Edit transforms, materials, etc. | 16.3 | Done |
| 16.5 | Viewport panel (ImGui) — render scene to offscreen framebuffer, display in ImGui::Image | Scene visible inside editor | 16.2 | Done |
| 16.6 | Editor camera — orbit + fly modes, independent from game camera | Navigate scene freely | 11.5c, 16.5 | Done |
| 16.7 | Console panel (ImGui) — log viewer with severity filtering | Logs visible in editor | 3.1, 16.2 | Done |
| 16.8 | Play/Stop mode — snapshot scene state → simulate → restore on stop | Safe simulation loop | Phase 13 | Done |
| 16.9 | Gizmos — translate/rotate/scale handles (rendered in viewport) | Visual entity manipulation | 16.5 | Done |
| 16.10 | Entity picking — click in viewport to select entity (color ID or raycast) | Select entities visually | 16.5, 16.3 | Done |
| 16.11 | Undo/Redo system — command pattern for all editor actions | Reversible editing | 16.4 | Done |
| 16.12 | Editor preferences — ImGui style, camera speed, grid settings | Configurable editor | 16.2 | Done |
| 16.13 | Create primitives from editor — right-click hierarchy → Add Cube/Sphere/etc. | Spawn primitives in editor | 14.7, 16.3 | Done |

**ImGui Panels:**
- **Viewport** — offscreen render target displayed via `ImGui::Image()`
- **Hierarchy** — `ImGui::TreeNode()` per entity, drag-drop for reparenting
- **Inspector** — `ImGui::DragFloat3()`, `ImGui::ColorEdit4()`, etc. per component
- **Console** — `ImGui::TextUnformatted()` with severity color coding
- **Asset Browser** — (deferred to Phase 18, depends on asset hot-reload)

**Validation:** Open editor. Create entities via primitives. Edit transforms in inspector. See changes in viewport with shadows. Press Play — objects simulate. Press Stop — scene restores. Undo/Redo works.

---

## Phase 17: Physics
**Goal:** Rigid body simulation with collision detection. Runs only in play mode (Phase 16.8).

| Step | Task | Deliverable | Depends On |
|------|------|-------------|------------|
| 17.1 | Jolt Physics integration — init, shutdown, world creation | Physics engine linked | Phase 16.8 (play mode) |
| 17.2 | `RigidBodyComponent` — mass, type (static/dynamic/kinematic) | Physics as ECS component | Phase 10 |
| 17.3 | `ColliderComponent` — box, sphere, capsule, mesh shapes | Collision shapes defined | 17.2 |
| 17.4 | `PhysicsSystem` — step simulation, sync transforms, play mode only | Simulation runs during play | 17.1, 16.8 |
| 17.5 | Inspector integration (ImGui) — edit rigid body & collider properties | Tweak physics in editor | 17.2, 17.3, 16.4 |
| 17.6 | Collider gizmos — wireframe shapes rendered in editor viewport | Visualize collision shapes | 17.3, 16.9 |
| 17.7 | Physics debug draw (ImGui overlay) — contact points, broadphase | Debug physics visually | 17.4, 11.7 |
| 17.8 | Raycasting API — `PhysicsWorld::Raycast()` | Physics queries available | 17.1 |
| 17.9 | Collision callbacks — `OnCollisionEnter/Stay/Exit` via ECS events | Gameplay collision response | 17.4 |

**Validation:** Play mode: objects fall with gravity, collide, bounce. Stop mode: scene restores. Collider wireframes visible in editor. Raycast picks physics objects.

---

## Phase 18: Asset Browser & Hot-Reload - DONE
**Goal:** Editor asset management with live reloading.

| Step | Task | Deliverable | Depends On | Status |
|------|------|-------------|------------|--------|
| 18.1 | Asset browser panel (ImGui) — directory tree, thumbnails, drag-drop | Browse project assets | Phase 12, 16.2 | ✅ Done |
| 18.2 | File watcher — detect source asset changes on disk | Change detection working | Phase 4 | ✅ Done |
| 18.3 | Auto re-import — source change triggers GenesisImporter → `.gena` update | Assets auto-reimport | 18.2, 12.6 | ✅ Done |
| 18.4 | Hot-reload — runtime swaps asset data via AssetHandle<T> | Live asset updates | 18.3, 12.3 | ✅ Done |
| 18.5 | Drag-drop from asset browser to viewport/inspector | Assign meshes, textures, materials | 18.1, 16.4 | ✅ Done |
| 18.6 | Asset import settings panel (ImGui) — per-asset config | Configure import options | 18.1, 12.6 | ✅ Done |

**Validation:** Modify a .png in external editor. Asset browser detects change. Texture re-imports. Viewport updates live without restart.

---

## Phase 19: Animation
**Goal:** Skeletal animation system with blending.

| Step | Task | Deliverable | Depends On |
|------|------|-------------|------------|
| 19.1 | Skeleton data — bone hierarchy, bind pose | Skeleton type defined | Phase 12 |
| 19.2 | AnimationClip — keyframe data, sampling | Clips load and sample | 19.1 |
| 19.3 | AnimationPlayer — play, pause, blend between clips | Animation playback | 19.2 |
| 19.4 | Skinning compute shader — GPU bone transforms | Meshes deform on GPU | 19.3, Phase 8 |
| 19.5 | `AnimationComponent` + ECS integration | Animation as component | 19.3, Phase 10 |
| 19.6 | Animation import — Assimp skeleton/clip → `.gena` | Import animated meshes | 19.1, 12.6 |
| 19.7 | Animation inspector (ImGui) — preview, timeline scrub | Edit animations in editor | 19.5, 16.4 |

**Validation:** Import animated FBX. Play animation in editor. Blending works between idle/walk clips.

---

## Phase 20: Audio
**Goal:** Spatial audio system.

| Step | Task | Deliverable | Depends On |
|------|------|-------------|------------|
| 20.1 | Audio backend — miniaudio or FMOD integration | Audio device init/shutdown | Phase 11 |
| 20.2 | AudioClip asset — load .wav/.ogg via asset system | Audio files load | 20.1, Phase 12 |
| 20.3 | `AudioSourceComponent` — play, stop, volume, loop | Sound as ECS component | 20.2, Phase 10 |
| 20.4 | `AudioListenerComponent` — 3D audio relative to listener | Spatial audio works | 20.3 |
| 20.5 | AudioSystem — mix, spatialize, update per frame | Audio runs in main loop | 20.3, 20.4 |
| 20.6 | Audio inspector (ImGui) — preview clips, tweak properties | Edit audio in editor | 20.3, 16.4 |

**Validation:** Place audio source in scene. Enter play mode. Sound plays. Move camera — spatialization changes.

---

## Phase 21: Scripting
**Goal:** Gameplay scripting layer.

| Step | Task | Deliverable | Depends On |
|------|------|-------------|------------|
| 21.1 | Scripting API design — C++ native scripting interface | Script interface defined | Phase 10, Phase 11 |
| 21.2 | `ScriptComponent` — binds script to entity | Scripts as components | 21.1 |
| 21.3 | Script lifecycle — `OnCreate`, `OnUpdate`, `OnDestroy` | Script callbacks run | 21.2, 16.8 |
| 21.4 | Script ↔ ECS bridge — scripts read/write components | Scripts access engine | 21.3 |
| 21.5 | Optional: Lua/Wren VM integration | Hot-reloadable scripting | 21.4 |
| 21.6 | Script inspector (ImGui) — exposed properties in editor | Tweak script values | 21.2, 16.4 |

**Validation:** Attach script to entity. Play mode runs script. Script moves entity. Stop mode resets.

---

## Phase 22: UI System
**Goal:** Game-facing immediate-mode UI (distinct from ImGui editor UI).

| Step | Task | Deliverable | Depends On |
|------|------|-------------|------------|
| 22.1 | UI render pass — screen-space quads, text rendering | UI renders on screen | Phase 8, Phase 9 |
| 22.2 | Font loading — SDF or bitmap font atlas via asset system | Text renders | 22.1, Phase 12 |
| 22.3 | UI widget library — button, label, slider, panel | Basic UI elements | 22.1 |
| 22.4 | UI layout — anchors, flex, stacking | UI responsive to resolution | 22.3 |
| 22.5 | UI input — mouse/keyboard/gamepad navigation | UI interactive | 22.3, Phase 4.5 |
| 22.6 | UI editor panel (ImGui) — preview and edit game UI | Design UI in editor | 22.3, 16.4 |

**Validation:** Game HUD renders. Buttons respond to clicks. UI scales with resolution. Editor previews game UI.

---

## Phase 23: Terrain & Environment
**Goal:** Outdoor rendering systems.

| Step | Task | Deliverable | Depends On |
|------|------|-------------|------------|
| 23.1 | Heightmap terrain — LOD mesh, GPU tessellation | Terrain renders | Phase 8 |
| 23.2 | Terrain texturing — multi-layer splatmap blending | Terrain textured | 23.1 |
| 23.3 | Skybox / procedural sky | Sky renders | Phase 8 |
| 23.4 | Fog — distance + height fog | Atmospheric fog | 23.3 |
| 23.5 | Water — planar reflection, refraction | Water surface renders | Phase 8 |
| 23.6 | Vegetation — instanced grass, tree billboards | Foliage renders | 23.1 |
| 23.7 | Terrain editor tools (ImGui) — brush sculpt, paint layers | Edit terrain in editor | 23.1, 16.9 |

**Validation:** Open terrain scene. Sculpt terrain in editor. Terrain renders with textures, sky, fog, water.

---

## Phase 24: Advanced Rendering
**Goal:** Production-quality visual features.

| Step | Task | Deliverable | Depends On |
|------|------|-------------|------------|
| 24.1 | Screen-space ambient occlusion (SSAO/GTAO) | AO post-process | Phase 9 |
| 24.2 | Screen-space reflections (SSR) | Reflections | Phase 9 |
| 24.3 | Bloom — compute-based downsample/upsample | HDR bloom | Phase 9 |
| 24.4 | Tone mapping + color grading | Final color output | 24.3 |
| 24.5 | Anti-aliasing — TAA or FXAA | Edge smoothing | Phase 9 |
| 24.6 | Render settings panel (ImGui) — toggle features, tweak params | Debug rendering | 24.1-24.5, 16.4 |

**Validation:** Scene renders with AO, reflections, bloom, tonemapping. Toggle each feature in editor.

---

## Phase 25: Build & Packaging
**Goal:** Ship standalone game builds.

| Step | Task | Deliverable | Depends On |
|------|------|-------------|------------|
| 25.1 | Asset packing — all `.gena` files into archive (`.pak`) | Assets bundled | Phase 12 |
| 25.2 | Build pipeline — strip editor code, configure release | Release build compiles | All phases |
| 25.3 | Startup scene config — game launches into specified scene | Game starts correctly | Phase 13 |
| 25.4 | Platform packaging — Windows executable + assets | Distributable game | 25.1-25.3 |

**Validation:** Build standalone game. Game launches without editor. Loads startup scene. Runs at target framerate.

---

## Phase Summary

| Phase | Name | Status |
|-------|------|--------|
| 0 | Foundation Setup | ✅ DONE |
| 1 | Core Types & Memory | ✅ DONE |
| 2 | Core Containers & Utilities | ✅ DONE |
| 3 | Logging & Math | ✅ DONE |
| 4 | Platform Abstraction | ✅ DONE |
| 5 | Job System | ✅ DONE |
| 6 | Vulkan Bootstrap | ✅ DONE |
| 7 | Geometry Pipeline | ✅ DONE |
| 8 | Bindless & Textures | ✅ DONE |
| 9 | Frame Graph | ✅ DONE |
| 10 | ECS | ✅ DONE |
| 11 | Runtime & Main Loop | ✅ DONE |
| 12 | Asset System | ✅ DONE |
| 13 | Scene System | ✅ DONE |
| 14 | Primitives & Default Scene | ✅ DONE |
| 15 | Shadows | ✅ DONE |
| 16 | Editor Core | ✅ DONE |
| 17 | Physics | ⬜ |
| 18 | Asset Browser & Hot-Reload | ✅ DONE |
| 19 | Animation | ⬜ |
| 20 | Audio | ⬜ |
| 21 | Scripting | ⬜ |
| 22 | UI System | ⬜ |
| 23 | Terrain & Environment | ⬜ |
| 24 | Advanced Rendering | ⬜ |
| 25 | Build & Packaging | ⬜ |
