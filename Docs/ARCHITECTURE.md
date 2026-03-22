# Genesis Engine — Complete Architecture Design

> Version: 1.1.0  
> Status: Foundation + Implementation In Progress  
> Last Updated: 2026-03-21

---

## Table of Contents

1. [Layered Architecture](#1-layered-architecture)
2. [Module Responsibilities](#2-module-responsibilities)
3. [Dependency Rules](#3-dependency-rules)
4. [Data Flow Model](#4-data-flow-model)
5. [Memory Architecture](#5-memory-architecture)
6. [ECS Design](#6-ecs-design)
7. [Job System Architecture](#7-job-system-architecture)
8. [Asset System Design](#8-asset-system-design)
9. [Scene System Design](#9-scene-system-design)
10. [Engine Initialization Flow](#10-engine-initialization-flow)
11. [Build System Architecture](#11-build-system-architecture)
12. [Folder Structure](#12-folder-structure)

---

## 1. Layered Architecture

Genesis uses a strict layered architecture. Each layer may **only** depend on layers below it. No upward dependencies. No circular dependencies. No exceptions.

```
┌─────────────────────────────────────────────────────────────┐
│  LAYER 5: GAME LAYER                                        │
│  Sandbox, RPG, Racing, Platformer                           │
│  Links: Engine (static/shared)                              │
│  Rule: NO engine modifications. Uses public API only.       │
├─────────────────────────────────────────────────────────────┤
│  LAYER 4: EDITOR LAYER                                      │
│  SceneEditor, AssetBrowser, Inspector, Console              │
│  Links: Engine Runtime + ImGui                              │
│  Rule: Optional. Engine runs without editor.                │
├─────────────────────────────────────────────────────────────┤
│  LAYER 3: HIGH-LEVEL ENGINE SYSTEMS                         │
│  Scene, Physics, Gameplay (Animation lives in Scene)        │
│  Links: Layer 2 modules                                     │
│  Rule: Compose Layer 2 systems. Some mutual deps allowed.   │
├─────────────────────────────────────────────────────────────┤
│  LAYER 2: ENGINE CORE SYSTEMS                               │
│  ECS, JobSystem, Renderer, Asset, Platform, Runtime         │
│  Links: Core (Layer 1)                                      │
│  Rule: May depend on Core only. Never on each other.        │
├─────────────────────────────────────────────────────────────┤
│  LAYER 1: FOUNDATION                                        │
│  Core: Memory, Math, Containers, Log, Types, Assert, Prof.  │
│  Links: External (Layer 0)                                  │
│  Rule: Zero engine dependencies. Pure utility.              │
├─────────────────────────────────────────────────────────────┤
│  LAYER 0: EXTERNAL                                          │
│  Vulkan SDK, SDL3/GLFW, Tracy, stb, mimalloc, etc.          │
│  Rule: Vendored or system-installed. Never modified.        │
└─────────────────────────────────────────────────────────────┘
```

### Layer Dependency Matrix

| Module         | Layer | May Depend On                          |
|----------------|-------|----------------------------------------|
| Core           | 1     | External only                          |
| Platform       | 2     | Core                                   |
| JobSystem      | 2     | Core                                   |
| ECS            | 2     | Core                                   |
| Renderer       | 2     | Core, Platform (window handle only)    |
| Asset          | 2     | Core, Platform (file I/O)              |
| Runtime        | 2     | Core, Platform                         |
| Scene          | 3     | Core, ECS, Asset, Physics, Gameplay    |
| Physics        | 3     | Core, ECS, JobSystem, Scene, Gameplay  |
| Gameplay       | 3     | Core, ECS, Platform                    |
| Editor         | 4     | All Engine modules                     |
| Game           | 5     | All Engine modules (public API only)   |

### Critical Rules

- **Layer 2 modules MUST NOT depend on each other.** The Runtime module orchestrates them via dependency injection.
- **Runtime owns the composition.** It constructs all systems and passes references downward.
- **No module may `#include` headers from a higher layer.**
- **Renderer NEVER knows about ECS.** The Runtime bridges them by feeding render data extracted from ECS into the Renderer.

---

## 2. Module Responsibilities

### 2.1 Core (Layer 1) — `Engine/Core/`

The absolute foundation. Every other module depends on Core.

| Sub-module       | Responsibility                                                    |
|------------------|-------------------------------------------------------------------|
| **Types**        | `u8, u16, u32, u64, i8..i64, f32, f64, usize, isize`. Handle types. Result<T,E>. |
| **Assert**       | `GEN_ASSERT`, `GEN_VERIFY`, `GEN_FATAL`. Debug-only and always-on variants. |
| **Memory**       | Allocator interface. LinearAllocator, PoolAllocator, StackAllocator, FrameAllocator. Global allocator registry (NOT global state — passed through EngineContext). |
| **Math**         | `Vec2, Vec3, Vec4, Mat3x3, Mat4x4, Quat, AABB, Frustum, Plane, Ray`. SIMD via intrinsics. Column-major matrices (Vulkan convention). Right-handed coordinate system. |
| **Containers**   | `Array<T>` (dynamic), `FixedArray<T,N>`, `HashMap<K,V>`, `SparseSet<T>`, `RingBuffer<T>`, `FreeList`. All allocator-aware. |
| **Log**          | `GEN_LOG_TRACE/DEBUG/INFO/WARN/ERROR/FATAL`. Category-based. Format-string based (fmtlib style). Thread-safe sink architecture. |
| **Profiling**    | `GEN_PROFILE_SCOPE("name")`, `GEN_PROFILE_FUNCTION()`. Tracy integration point. Zero-cost when disabled. |
| **String**       | `StringView` (non-owning), `StringId` (hashed), `String` (owning, allocator-aware). |

**Rules:**
- No allocation in any math operation.
- All containers take an `Allocator*` parameter.
- No `std::string`, `std::vector`, `std::unordered_map` in engine code (game code may use them).
- No exceptions. Error handling via `Result<T, Error>` or error codes.

### 2.2 Platform (Layer 2) — `Engine/Platform/`

| Sub-module       | Responsibility                                                    |
|------------------|-------------------------------------------------------------------|
| **Window**       | Window creation, resize, fullscreen, multi-monitor. Returns opaque `WindowHandle`. |
| **Input**        | Keyboard, mouse, gamepad. Polled state + event queue. Action mapping layer. |
| **FileSystem**   | Async and sync file I/O. Path abstraction. Directory watching (hot-reload). |
| **Timer**        | High-precision clock. `DeltaTime`, `TotalTime`, `FixedTimeStep`. |
| **Threading**    | Thread creation, mutex, condition variable, atomic wrappers. Thin OS abstraction. |
| **DynamicLib**   | Plugin/DLL loading for hot-reload and editor extensions. |

**Rules:**
- All platform calls go through this module. No direct `Win32` calls elsewhere.
- Window and Input must be decoupled (Input reads events, doesn't own the window).
- FileSystem operations return `Result<T, FileError>`.

### 2.3 Job System (Layer 2) — `Engine/JobSystem/`

| Component          | Responsibility                                                  |
|--------------------|-----------------------------------------------------------------|
| **WorkerPool**     | Fixed thread pool (num_cores - 1 workers + main thread).       |
| **JobQueue**       | Lock-free work-stealing deques per worker.                     |
| **Job**            | Small fixed-size struct: function pointer + data + counter.    |
| **Counter**        | Atomic counter for dependency tracking.                        |
| **JobGraph**       | DAG of jobs with explicit parent/child dependencies.           |
| **ParallelFor**    | Automatic splitting of ranges across workers.                  |

**Rules:**
- Jobs are fire-and-forget with counter-based synchronization.
- No heap allocation to create a job. Jobs are fixed-size (64 or 128 bytes, cache-line aligned).
- Main thread participates in work stealing while waiting.
- No `std::future`, no `std::async`.

### 2.4 ECS (Layer 2) — `Engine/ECS/`

| Component            | Responsibility                                                 |
|----------------------|----------------------------------------------------------------|
| **EntityManager**    | Create/destroy entities. Generational index model.             |
| **ComponentStorage** | Archetype-based SoA storage. Chunk allocation.                 |
| **SystemScheduler**  | Topological sort of systems. Parallel execution via JobSystem. |
| **Query**            | Type-safe component queries with read/write access declaration.|
| **EventBus**         | Typed event dispatch. Frame-buffered. No dynamic allocation.   |
| **CommandBuffer**    | Deferred entity/component operations for thread safety.        |

**Rules:**
- Components are POD structs. No virtual functions. No pointers (use handles).
- Systems declare explicit read/write dependencies for automatic parallelization.
- Archetype transitions (add/remove component) are batched and deferred.
- 16KB chunk size for archetype storage (fits L1 cache).

### 2.5 Renderer (Layer 2) — `Engine/Renderer/`

See [RENDERING_RULES.md](RENDERING_RULES.md) for full Vulkan architecture.

| Component              | Responsibility                                              |
|------------------------|-------------------------------------------------------------|
| **RHI**                | Render Hardware Interface. Abstract GPU operations.          |
| **VulkanBackend**      | Vulkan implementation of RHI.                                |
| **FrameGraph**         | Declare render passes, resources, dependencies. Auto barriers. |
| **ShaderSystem**       | SPIR-V loading, reflection, pipeline layout generation.      |
| **MaterialSystem**     | Material definitions, parameter binding, instancing.         |
| **MeshSystem**         | Vertex/index buffer management. Mesh LOD.                    |
| **DescriptorManager**  | Bindless descriptor set management.                          |
| **PipelineCache**      | PSO caching, async pipeline compilation.                     |
| **CommandManager**     | Per-frame command buffer allocation and submission.           |

**Rules:**
- Renderer is 100% isolated from ECS. Receives `RenderList` from Runtime.
- No Vulkan types in public API. All behind RHI abstraction.
- Triple-buffered frames (N=3 frames in flight).
- Zero allocations during frame rendering.

### 2.6 Asset System (Layer 2) — `Engine/Asset/`

| Component            | Responsibility                                                 |
|----------------------|----------------------------------------------------------------|
| **AssetRegistry**    | Maps AssetId → metadata, type, path, load state.              |
| **AssetLoader**      | Async loading via JobSystem. Priority queue.                   |
| **AssetHandle<T>**   | Type-safe, ref-counted handle. Indirection through slot map.   |
| **Genesis Importer** | Offline tool: converts FBX/source meshes to GENA binary format.|
| **GenaReader**       | Runtime reader for GENA format (submesh bounds, names).       |

**Rules:**
- All assets accessed through handles. Never raw pointers.
- Loading is always async. Synchronous load only for bootstrap.
- Binary format for runtime. Human-readable (JSON/TOML) for source.
- Asset lifetime is explicit: `Load → Ready → InUse → Release → Unloaded`.

### 2.7 Scene (Layer 3) — `Engine/Scene/`

| Component              | Responsibility                                              |
|------------------------|-------------------------------------------------------------|
| **World**              | Top-level container. Owns ECS registry + scene data.        |
| **TransformSystem**   | Hierarchical transforms. SoA storage. Dirty flag propagation.|
| **Prefab**             | Entity templates. Instantiate as archetype.                 |
| **SceneSerializer**   | Save/load world state. Binary format (colliders, gameplay). |
| **SceneManager**      | Multiple world support. Scene transitions.                 |
| **AnimationSystem**   | Skeletal animation: clip sampling, interpolation, bone matrices. |
| **CameraSystem**      | Camera components and view/projection setup.                |

**Rules:**
- Transform is NOT in a scene graph tree. It's a flat SoA array with parent indices.
- World-to-local transforms computed in batch by TransformSystem.
- Scene changes are transactional (begin/commit).

### 2.8 Physics (Layer 3) — `Engine/Physics/`

| Component                | Responsibility                                              |
|--------------------------|-------------------------------------------------------------|
| **PhysicsBroadphase**    | Uniform-grid broadphase for collision pair generation.      |
| **PhysicsNarrowphase**   | Primitive contacts: box, sphere, capsule, plane.            |
| **PhysicsSystem**        | Fixed-step solver. Integrates with ECS.                     |
| **PhysicsQueries**       | Raycast, overlap sphere, sweep capsule.                      |
| **CharacterControllerSystem** | Kinematic controller; gameplay bridge (interact, damage, zones). |

**Rules:**
- Fixed timestep simulation (default 60Hz).
- Physics data is ECS components (`PhysicsBodyComponent`, `ColliderComponent`). PhysicsSystem reads/writes them.
- Character controller drives camera follow and vertical-slice gameplay events.

### 2.9 Gameplay (Layer 3) — `Engine/Gameplay/`

| Component               | Responsibility                                              |
|-------------------------|-------------------------------------------------------------|
| **GameplayWorld**       | Orchestrates gameplay subsystems; play-mode bootstrap.     |
| **GameplaySubsystemRegistry** | Registers and runs gameplay systems.                 |
| **InputActionRuntime**  | Evaluates input action maps (pressed/held/released, axes).  |
| **GameplayEventQueue**  | Frame/fixed/deferred event dispatch (double-buffered).       |
| **GameplayTag**         | Tag registry and tag containers on entities.                 |
| **AbilitySystem**       | Ability activation/tick/end with event emission.            |
| **GameplayComponents**  | CharacterController, CameraFollow, Health, Team, Interactable, etc. |

**Rules:**
- Gameplay layer depends only on Core, ECS, Platform.
- Physics and Scene may depend on Gameplay for character-controller and serialization integration.

### 2.10 Runtime (Layer 2) — `Engine/Runtime/`

The **orchestrator**. Owns all systems, manages their lifetime, and runs the main loop.

| Component              | Responsibility                                              |
|------------------------|-------------------------------------------------------------|
| **EngineContext**       | Non-global container for all engine systems. Passed by ref. |
| **EngineConfig**       | Startup configuration loaded from file/command-line.        |
| **MainLoop**           | Fixed-timestep update + variable render. Frame pacing.      |
| **SystemRegistry**     | Ordered list of systems with init/update/shutdown hooks.    |
| **ModuleManager**      | Initialize/shutdown modules in dependency order.            |
| **AssetManager**       | Runtime asset orchestration: watcher events, database scan, NeedsReimport checks, GUID→handle loading. |

**Rules:**
- `EngineContext` is the ONLY thing that holds system pointers. It's created on the stack in `main()`.
- No singletons. No service locators. Systems receive dependencies via constructor injection.
- Main loop: `PollInput → FixedUpdate(dt) → Update(dt) → PrepareRender → Render → Present`.

### 2.11 Editor (Layer 4) — `Editor/`

The editor composes Runtime + Scene + Asset systems and provides authoring UI.

| Component               | Responsibility                                              |
|-------------------------|-------------------------------------------------------------|
| **EditorApp**           | Resolves project root, initializes editor/runtime bridge, owns panels. |
| **AssetBrowserPanel**   | Browses `ProjectAssets/`, supports folder navigation, source asset listing, drag/drop, and reimport actions. |
| **ImportSettingsPanel** | Per-asset import settings and explicit reimport trigger.    |

**Asset Browser implementation (current):**
- Project asset root is always resolved as `<GenesisRoot>/ProjectAssets`.
- Directory tree and immediate folder/file visibility come from filesystem enumeration.
- Asset metadata (GUID/type/runtime mapping) is augmented from `AssetDatabase`.
- Newly created folders appear immediately without requiring descriptors.
- Logical identity for source assets is `AssetID` (stored on browser entries and scene data).

**Rules:**
- Editor remains optional; engine runtime works without editor.
- Editor does not bypass Runtime orchestration for asset loading/reimport.

---

## 3. Dependency Rules

### Strict Dependency Policy

```
ALLOWED:
  Core          → External
  Platform      → Core
  JobSystem     → Core
  ECS           → Core
  Renderer      → Core, Platform::WindowHandle (opaque handle only)
  Asset         → Core, Platform::FileSystem
  Runtime       → Core, Platform, JobSystem, ECS, Renderer, Asset, Scene, Physics, Gameplay
  Scene         → Core, ECS, Asset, Physics, Gameplay (private)
  Physics       → Core, ECS, JobSystem, Scene, Gameplay
  Gameplay      → Core, ECS, Platform
  Editor        → Everything in Engine
  Game          → Engine public API

FORBIDDEN:
  Core          → ANYTHING in Engine
  Platform      → ECS, Renderer, Asset, Scene, Physics, Gameplay
  JobSystem     → ECS, Renderer, Asset, Scene, Physics, Gameplay, Platform
  ECS           → Renderer, Asset, Scene, Physics, Gameplay, Platform, JobSystem
  Renderer      → ECS, Asset, Scene, Physics, Gameplay, JobSystem
  Asset         → ECS, Renderer, Scene, Physics, Gameplay, JobSystem
  Gameplay      → Renderer, Asset, Scene, Physics
  Game          → Engine internals (Private/ headers)
```

### Enforcement

- CMake `target_link_libraries` strictly controls what each module can see.
- Public include paths are the ONLY visible API.
- CI will run include-what-you-use (IWYU) and dependency graph validation.

---

## 4. Data Flow Model

### Frame Data Flow

```
Input Events (Platform)
        │
        ▼
┌─────────────────┐
│   Main Loop     │ (Runtime)
│   (EngineCtx)   │
└────────┬────────┘
         │
    ┌────┴────┐
    │         │
    ▼         ▼
┌────────┐ ┌──────────┐
│ Fixed  │ │ Variable │
│ Update │ │ Update   │
│ (ECS)  │ │ (ECS)    │
└───┬────┘ └────┬─────┘
    │            │
    ▼            ▼
Physics      Animation,
Simulation   Gameplay
    │            │
    └─────┬──────┘
          │
          ▼
┌─────────────────┐
│ Render Prepare  │  Extract visible entities from ECS
│ (Runtime bridge)│  Build RenderList (meshes, materials, transforms)
└────────┬────────┘
         │
         ▼
┌─────────────────┐
│ Frame Graph     │  Declare passes, resources, dependencies
│ Compilation     │  Compute execution order, insert barriers
└────────┬────────┘
         │
         ▼
┌─────────────────┐
│ Command Buffer  │  Record draw calls, dispatches
│ Recording       │  Per-pass parallel recording
└────────┬────────┘
         │
         ▼
┌─────────────────┐
│ GPU Submission  │  Submit to Vulkan queues
│ & Present       │  Signal fences, present swapchain
└─────────────────┘
```

### Key Data Structures Flowing Between Systems

| Data                  | From              | To                | Lifetime            |
|-----------------------|-------------------|-------------------|---------------------|
| `InputState`          | Platform          | Runtime → ECS     | Per-frame           |
| `DeltaTime`           | Platform::Timer   | Runtime → All     | Per-frame           |
| `RenderList`          | Runtime (from ECS)| Renderer          | Per-frame (frame alloc) |
| `TransformBuffer`     | Scene::Transform  | Renderer (GPU)    | Per-frame upload    |
| `CommandBuffers`      | Renderer          | Vulkan Queue      | Per-frame (pooled)  |
| `AssetData`           | AssetLoader       | Any requesting    | Asset lifetime      |
| `PhysicsResults`      | Physics           | ECS Components    | Per-fixed-step      |

---

## 5. Memory Architecture

### 5.1 Allocator Hierarchy

```
                    ┌──────────────────┐
                    │  System Allocator │  (mimalloc or OS malloc)
                    │  (startup only)   │
                    └────────┬─────────┘
                             │
              ┌──────────────┼──────────────┐
              │              │              │
     ┌────────▼──────┐ ┌────▼─────┐ ┌─────▼───────┐
     │ Frame Alloc   │ │ Pool     │ │ Stack Alloc  │
     │ (per-frame)   │ │ Allocators│ │ (scoped)     │
     │ 2 × 16MB      │ │ (typed)  │ │              │
     └───────────────┘ └──────────┘ └──────────────┘
```

### 5.2 Allocator Types

| Allocator          | Use Case                                  | Allocation | Deallocation    |
|--------------------|-------------------------------------------|------------|-----------------|
| **LinearAllocator**| Frame-temporary data, command lists        | O(1) bump  | Reset entire    |
| **StackAllocator** | Scoped temp data with LIFO dealloc        | O(1) bump  | O(1) pop        |
| **PoolAllocator**  | Fixed-size objects (entities, components)  | O(1)       | O(1) free-list  |
| **BlockAllocator** | Variable-size with buddy system            | O(log n)   | O(log n) merge  |
| **SystemAllocator**| Startup/shutdown only. Debug-tracked.      | malloc     | free            |

### 5.3 Allocator Interface

```cpp
// Every allocator implements this interface
struct Allocator {
    virtual void* Allocate(usize size, usize alignment) = 0;
    virtual void  Deallocate(void* ptr) = 0;
    virtual void  Reset() {} // Optional: bulk deallocation
    
    // Typed helpers (non-virtual, inline)
    template<typename T, typename... Args>
    T* New(Args&&... args);
    
    template<typename T>
    void Delete(T* ptr);
};
```

### 5.4 Frame Allocator Strategy

- **Double-buffered**: Two linear allocators, swap each frame.
- **Size**: 16MB each (configurable). Asserts on overflow in debug.
- **Usage**: Temporary arrays, string formatting, render list building.
- **Reset**: Automatic at end of frame. Zero-cost.

### 5.5 Memory Rules

1. **All engine containers take `Allocator*`** — no implicit `new`/`delete`.
2. **Hot path = Frame allocator or pool.** Never system allocator.
3. **GPU memory managed separately** through Vulkan Memory Allocator (VMA).
4. **Every allocation is tagged** in debug mode (category + file + line).
5. **Leak detection** in debug: track all allocations, report at shutdown.
6. **No `std::shared_ptr`** in engine code. Use explicit ownership + handles.
7. **`std::unique_ptr`** only for RAII of system-level resources at startup.

### 5.6 Resource Ownership Model

```
Ownership Hierarchy:
  EngineContext          → owns all systems (unique_ptr)
    ├─ AssetRegistry     → owns loaded asset data (pool allocator)
    ├─ ECS::Registry     → owns component data (archetype chunks)
    ├─ Renderer          → owns GPU resources (VMA)
    ├─ JobSystem         → owns worker threads
    └─ Platform          → owns OS handles (windows, etc.)

Shared Access:
  AssetHandle<T>     → ref-counted ticket into AssetRegistry
  Entity             → generational index into ECS::Registry
  GPUBuffer/Texture  → opaque handle into Renderer resource pool
```

---

## 6. ECS Design

### 6.1 Entity Model

```cpp
// 64-bit entity ID: 32-bit index + 32-bit generation
struct Entity {
    u32 index;
    u32 generation;
    
    bool operator==(Entity other) const;
    bool IsValid() const;
    static constexpr Entity Invalid();
};
```

- **Generational indices** prevent use-after-destroy bugs.
- **Recycling**: When entity is destroyed, index is recycled, generation incremented.
- **Max entities**: 4 billion (u32 index). Practical limit set by memory.

### 6.2 Component Storage — Archetype Model

```
Archetype = unique set of component types
e.g., Archetype{Transform, Mesh, Material} vs Archetype{Transform, RigidBody}

Each archetype stores components in SoA layout within fixed-size chunks:

Archetype [Transform, Mesh, Material]:
┌─────────────────────────────────────────────────────────┐
│ Chunk 0 (16KB)                                          │
│ ┌──────────────┬──────────────┬───────────────┐        │
│ │ Transform[0] │ Mesh[0]      │ Material[0]   │        │
│ │ Transform[1] │ Mesh[1]      │ Material[1]   │        │
│ │ Transform[2] │ Mesh[2]      │ Material[2]   │        │
│ │ ...          │ ...          │ ...           │        │
│ │ Transform[N] │ Mesh[N]      │ Material[N]   │        │
│ └──────────────┴──────────────┴───────────────┘        │
├─────────────────────────────────────────────────────────┤
│ Chunk 1 (16KB)                                          │
│ │ ... same SoA layout ...                      │        │
└─────────────────────────────────────────────────────────┘
```

**Why 16KB chunks:**
- Fits entirely in L1 cache (32-64KB typical).
- Reduces TLB misses.
- Fixed size eliminates fragmentation.
- Easy to parallelize: one job per chunk.

### 6.3 System Scheduling

```
Systems declare their data access:
  TransformSystem:  Read<Velocity>, Write<Transform>
  PhysicsSystem:    Read<Transform>, Write<RigidBody, Velocity>
  RenderPrepSystem: Read<Transform, Mesh, Material>

Scheduler builds dependency graph from access declarations:
  PhysicsSystem ──→ TransformSystem ──→ RenderPrepSystem
  (writes Velocity)  (reads Velocity)   (reads Transform)

Independent systems run in parallel via JobSystem:
  Frame N:
    ├─ [Parallel] PhysicsSystem + AudioSystem + AISystem
    ├─ [Barrier]
    ├─ TransformSystem
    ├─ [Barrier]  
    └─ RenderPrepSystem
```

### 6.4 Query System

```cpp
// Systems declare queries
void MovementSystem(Query<Read<Velocity>, Write<Transform>>& query) {
    query.ForEach([](const Velocity& vel, Transform& transform) {
        transform.position += vel.linear * deltaTime;
    });
}

// Parallel iteration over chunks
void MovementSystemParallel(Query<Read<Velocity>, Write<Transform>>& query, JobSystem& jobs) {
    query.ForEachParallel(jobs, [](const Velocity& vel, Transform& transform) {
        transform.position += vel.linear * deltaTime;
    });
}
```

### 6.5 Cache Efficiency Strategy

1. **SoA within chunks**: Iterate one component type at a time → sequential cache access.
2. **Chunk iteration**: Systems iterate chunk-by-chunk → prefetch-friendly.
3. **Archetype sorting**: Frequently-queried archetypes packed together.
4. **Component ordering**: Hot components (Transform, Velocity) stored first in archetype layout.
5. **Command buffers**: Structural changes deferred to end of phase → no mid-iteration reallocation.
6. **Tag components**: Zero-size components for filtering — no storage cost, archetype differentiation only.

---

## 7. Job System Architecture

### 7.1 Thread Model

```
┌──────────────────────────────────────────────────┐
│ Main Thread                                       │
│ - Input polling                                   │
│ - Frame orchestration                             │
│ - GPU submission                                  │
│ - Participates in work-stealing when waiting      │
├──────────────────────────────────────────────────┤
│ Worker Thread 0        (Core 1)                   │
│ Worker Thread 1        (Core 2)                   │
│ Worker Thread 2        (Core 3)                   │
│ ...                                               │
│ Worker Thread N-2      (Core N-1)                 │
│ - Execute jobs from local queue                   │
│ - Steal from other worker queues when idle        │
├──────────────────────────────────────────────────┤
│ I/O Thread             (dedicated)                │
│ - Async file reads                                │
│ - Asset loading                                   │
│ - No compute work                                 │
└──────────────────────────────────────────────────┘
```

- **Worker count**: `std::thread::hardware_concurrency() - 2` (reserve 1 for main, 1 for I/O).
- **Thread affinity**: Set per-worker to minimize core migration.
- **No thread creation at runtime.** All threads created at startup.

### 7.2 Job Structure

```cpp
// 64 bytes — exactly one cache line
struct alignas(64) Job {
    using JobFunction = void(*)(void* data);
    
    JobFunction     function;       // 8 bytes
    void*           data;           // 8 bytes  (points into job's padding or external)
    AtomicCounter*  counter;        // 8 bytes  (decrement when complete)
    Job*            parent;         // 8 bytes  (parent job for hierarchical dependencies)
    u8              padding[32];    // 32 bytes (inline data storage for small payloads)
};
```

### 7.3 Work Scheduling — Work-Stealing Deques

```
Each worker has a local deque (Chase-Lev):
┌─────────────┐  ┌─────────────┐  ┌─────────────┐
│ Worker 0    │  │ Worker 1    │  │ Worker 2    │
│ ┌─────────┐ │  │ ┌─────────┐ │  │ ┌─────────┐ │
│ │ Job A   │ │  │ │ Job D   │ │  │ │ (empty) │ │
│ │ Job B   │ │  │ │ Job E   │ │  │ │         │ │
│ │ Job C   │ │  │ │         │ │  │ │         │ │
│ └─────────┘ │  │ └─────────┘ │  │ └─────────┘ │
└─────────────┘  └─────────────┘  └──────┬──────┘
                                         │ STEAL
                                         ▼
                                  Steals from Worker 0 or 1
```

**Push**: Producer pushes to bottom (LIFO — cache warm).  
**Pop**: Owner pops from bottom (LIFO).  
**Steal**: Thieves steal from top (FIFO — coarse work).

### 7.4 Synchronization Model

- **AtomicCounter**: Each job group has a counter. Jobs decrement on completion. Wait = spin + work-steal until counter reaches 0.
- **No locks in job execution.** Only lock-free atomics.
- **Kick pattern**: `CreateJobs → KickJobs(counter) → DoOtherWork → WaitForCounter(counter)`.
- **Nested parallelism**: Jobs can spawn child jobs. Parent waits for children before completing.

### 7.5 Dependency Handling

```cpp
// Example: Parallel physics then sequential transform update
AtomicCounter physicsCounter;
AtomicCounter transformCounter;

// Kick N physics jobs
for (auto& chunk : physicsChunks) {
    jobSystem.Submit(PhysicsJob, &chunk, &physicsCounter);
}

// Transform depends on physics completing
jobSystem.WaitForCounter(&physicsCounter);

// Kick transform update
jobSystem.Submit(TransformJob, &transformData, &transformCounter);
jobSystem.WaitForCounter(&transformCounter);
```

---

## 8. Asset System Design

### 8.1 Asset Pipeline

```
SOURCE ASSETS              GENESIS IMPORTER             RUNTIME ASSETS
(Editor/Content)           (Offline Tool)                (Engine loads these)

model.fbx     ──────┐
texture.png   ──────┤    ┌──────────────────┐    ┌──────────────────┐
.gmat         ──────┼───→│ Genesis Importer │───→│ .gena (binary)    │
                    │    │ (Tools/)         │    │ .gmat (material)  │
                    │    └──────────────────┘    └──────────────────┘

.gena = Genesis Asset (binary mesh, submesh metadata, materials)
.gmat = Material definition (albedo, normal, etc.)
```

### 8.2 Asset Handle Model

```cpp
// Type-safe, ref-counted handle
template<typename T>
struct AssetHandle {
    u32 index;          // Slot in asset registry
    u32 generation;     // Generational check
    
    T*       Get();            // Returns nullptr if not loaded
    bool     IsLoaded() const;
    LoadState GetState() const; // Unloaded, Loading, Loaded, Failed
};

// Usage
AssetHandle<Mesh> meshHandle = assetRegistry.Load<Mesh>("meshes/hero.gena");
// ... later ...
if (Mesh* mesh = meshHandle.Get()) {
    renderer.Submit(mesh, transform);
}
```

### 8.3 Streaming Strategy

1. **Priority-based loading queue**: Visible objects first, LOD-based priority.
2. **Async I/O thread** reads file data into staging buffer.
3. **Job System** processes/decompresses asset data.
4. **GPU upload** for textures/meshes via transfer queue.
5. **Default assets** (pink texture, unit cube) shown while loading.
6. **Reference counting**: Assets auto-unload when refcount hits zero (with configurable grace period).

### 8.4 Serialization Format

**Runtime format (binary):**
```
[Header: 16 bytes]
  Magic:     4 bytes  "GENA"
  Version:   4 bytes
  Type:      4 bytes  (enum: Mesh, Texture, Shader, Material, Scene, ...)
  DataSize:  4 bytes

[Metadata: variable]
  Dependency count + AssetId list
  Type-specific metadata

[Payload: variable]
  Raw binary data (vertices, pixels, SPIR-V, etc.)
```

**Source format (JSON/TOML):**
- Human-readable for editor/tools.
- Converted to binary by AssetCompiler.
- Version controlled.

---

## 9. Scene System Design

### 9.1 World Structure

```cpp
struct World {
    ECS::Registry       registry;       // Owns all entities + components
    TransformStorage    transforms;     // SoA transform data
    StringId            name;
    bool                isActive;
    
    // No pointers to other systems — receives them via function params
};
```

- **Multiple worlds** supported (e.g., game world + UI world + preview world in editor).
- **World transitions**: Load new world, optionally keep persistent entities.

### 9.2 Scene Graph vs ECS Interaction

Genesis does NOT use a traditional scene graph tree. Instead:

```
Traditional Scene Graph (REJECTED):
  Root → Player → Weapon → Muzzle
       → Camera

Genesis Approach (ADOPTED):
  Flat SoA arrays with parent indices:

  Entity[0]: Transform{ pos, rot, scale, parent=NONE }     // Root
  Entity[1]: Transform{ pos, rot, scale, parent=0 }        // Player
  Entity[2]: Transform{ pos, rot, scale, parent=1 }        // Weapon
  Entity[3]: Transform{ pos, rot, scale, parent=2 }        // Muzzle
  Entity[4]: Transform{ pos, rot, scale, parent=0 }        // Camera
```

**Transform update (batch):**
1. Sort entities by hierarchy depth (parents first).
2. Process all depth-0 entities (roots): `worldMatrix = localMatrix`.
3. Process all depth-1 entities: `worldMatrix = parent.worldMatrix * localMatrix`.
4. Continue until all depths processed.
5. Result: flat `worldMatrix[]` array ready for GPU upload.

**Why this works:**
- Linear memory access → cache efficient.
- Parallelizable per depth level.
- No pointer chasing.
- Trivially serializable.

### 9.3 Transform Component

```cpp
struct LocalTransform {
    Vec3    position;       // 12 bytes
    Quat    rotation;       // 16 bytes
    Vec3    scale;          // 12 bytes
    u32     parentIndex;    // 4 bytes (UINT32_MAX = no parent)
    u8      dirtyFlag;      // 1 byte
    u8      hierarchyDepth; // 1 byte
    u8      pad[2];         // 2 bytes
};  // Total: 48 bytes

struct WorldTransform {
    Mat4x4  matrix;         // 64 bytes (computed, not set directly)
};
```

---

## 10. Engine Initialization Flow

### 10.1 Startup Sequence

```cpp
int main(int argc, char* argv[]) {
    // ── PHASE 1: Foundation ──
    EngineConfig config = EngineConfig::LoadFromFile("engine.cfg");
    config.ApplyCommandLineOverrides(argc, argv);
    
    SystemAllocator systemAlloc;        // Backed by mimalloc
    FrameAllocator frameAlloc(&systemAlloc, config.frameAllocSize);
    
    Log::Initialize(&systemAlloc);      // Log system first (everything logs)
    GEN_LOG_INFO("Genesis Engine v{}.{}.{}", MAJOR, MINOR, PATCH);
    
    // ── PHASE 2: Platform ──
    Platform platform;
    platform.Initialize(config);        // Clock, filesystem
    
    WindowDesc windowDesc{config.windowWidth, config.windowHeight, "Genesis"};
    WindowHandle window = platform.CreateWindow(windowDesc);
    
    // ── PHASE 3: Core Systems (no dependencies between them) ──
    JobSystem jobSystem;
    jobSystem.Initialize(config.workerThreadCount);
    
    InputSystem input;
    input.Initialize(&platform);
    
    // ── PHASE 4: Asset System ──
    AssetRegistry assetRegistry(&systemAlloc, &platform.GetFileSystem());
    
    // ── PHASE 5: Renderer ──
    RendererDesc rendererDesc{};
    rendererDesc.window = window;
    rendererDesc.vsync = config.vsync;
    rendererDesc.maxFramesInFlight = 3;
    
    Renderer renderer;
    renderer.Initialize(rendererDesc, &systemAlloc);
    
    // ── PHASE 6: ECS ──
    ECS::Registry ecsRegistry(&systemAlloc);
    ECS::SystemScheduler scheduler(&jobSystem);
    
    // ── PHASE 7: High-level Systems ──
    Scene::World gameWorld(&ecsRegistry);
    // Physics, Audio, etc.
    
    // ── PHASE 8: Engine Context Assembly ──
    EngineContext ctx{};
    ctx.config      = &config;
    ctx.allocator   = &systemAlloc;
    ctx.frameAlloc  = &frameAlloc;
    ctx.platform    = &platform;
    ctx.jobSystem   = &jobSystem;
    ctx.input       = &input;
    ctx.assets      = &assetRegistry;
    ctx.renderer    = &renderer;
    ctx.ecs         = &ecsRegistry;
    ctx.scheduler   = &scheduler;
    ctx.world       = &gameWorld;
    
    // ── PHASE 9: Game Module ──
    GameModule* game = CreateGame(ctx);  // Game DLL entry point
    game->Initialize(ctx);
    
    // ── PHASE 10: Main Loop ──
    MainLoop loop(ctx);
    loop.Run();
    
    // ── SHUTDOWN (reverse order) ──
    game->Shutdown(ctx);
    DestroyGame(game);
    // ... destroy in reverse order ...
    
    return 0;
}
```

### 10.2 System Registration Order

| Order | System                | Depends On            | Reason                            |
|-------|-----------------------|-----------------------|-----------------------------------|
| 1     | Log                   | —                     | Everything needs logging          |
| 2     | Platform (Clock, FS)  | Log                   | Time and file access              |
| 3     | Window                | Platform              | Renderer needs window handle      |
| 4     | JobSystem             | Log                   | Parallel systems need workers     |
| 5     | Input                 | Platform, Window      | Must poll after window exists     |
| 6     | AssetRegistry         | Platform::FS, JobSys  | Assets load from disk via jobs    |
| 7     | Renderer              | Window, AssetRegistry | Needs window + shader assets      |
| 8     | ECS Registry          | Log                   | Core data store                   |
| 9     | System Scheduler      | JobSystem, ECS        | Orchestrates ECS systems          |
| 10    | Scene/World           | ECS                   | Uses ECS registry                 |
| 11    | Physics               | ECS, JobSystem, Scene | Reads/writes ECS components       |
| 12    | Gameplay/GameplayWorld | ECS, Platform         | Input actions, subsystems        |
| 13    | Game Module           | Everything            | Last to init, first to shutdown   |

### 10.3 Main Loop

```cpp
void MainLoop::Run() {
    const f64 fixedDt = 1.0 / 60.0;  // 60 Hz fixed step
    f64 accumulator = 0.0;
    
    while (!ctx.platform->ShouldQuit()) {
        // Frame begin
        f64 dt = ctx.platform->GetTimer().DeltaTime();
        ctx.frameAlloc->Reset();
        
        // Input
        ctx.platform->PollEvents();
        ctx.input->Update();
        
        // Fixed update (physics, gameplay)
        accumulator += dt;
        while (accumulator >= fixedDt) {
            ctx.scheduler->RunFixedUpdateSystems(fixedDt);
            accumulator -= fixedDt;
        }
        
        // Variable update (animation, camera, UI)
        ctx.scheduler->RunUpdateSystems(dt);
        
        // Render preparation (extract from ECS → RenderList)
        RenderList renderList(ctx.frameAlloc);
        ctx.scheduler->RunRenderPrepSystems(renderList);
        
        // Render
        ctx.renderer->BeginFrame();
        ctx.renderer->Render(renderList);
        ctx.renderer->EndFrame();
        ctx.renderer->Present();
    }
}
```

---

## 11. Build System Architecture

### 11.1 CMake Module Structure

```
Genesis/
├── CMakeLists.txt              # Root: project definition, global settings
├── cmake/
│   ├── GenesisConfig.cmake     # Compiler flags, C++20, warnings
│   ├── GenesisDeps.cmake       # find_package for externals
│   └── GenesisModule.cmake     # Helper function: genesis_add_module()
├── Engine/
│   ├── CMakeLists.txt          # Umbrella: adds all engine subdirectories
│   ├── Core/CMakeLists.txt     # STATIC library: Genesis::Core
│   ├── Platform/CMakeLists.txt # STATIC library: Genesis::Platform
│   ├── JobSystem/CMakeLists.txt# STATIC library: Genesis::JobSystem
│   ├── ECS/CMakeLists.txt      # STATIC library: Genesis::ECS
│   ├── Renderer/CMakeLists.txt # STATIC library: Genesis::Renderer
│   ├── Asset/CMakeLists.txt    # STATIC library: Genesis::Asset
│   ├── Scene/CMakeLists.txt    # STATIC library: Genesis::Scene
│   ├── Physics/CMakeLists.txt  # STATIC library: Genesis::Physics
│   ├── Gameplay/CMakeLists.txt # STATIC library: Genesis::Gameplay
│   └── Runtime/CMakeLists.txt  # STATIC library: Genesis::Runtime
├── Editor/
│   └── CMakeLists.txt          # EXECUTABLE: GenesisEditor
└── Editor/Games/
    └── Sandbox/CMakeLists.txt  # EXECUTABLE: Sandbox
```

### 11.2 Library Boundaries

Every engine module is a **STATIC library** with an alias under the `Genesis::` namespace:

```cmake
# Engine/Core/CMakeLists.txt
add_library(GenesisCore STATIC)
add_library(Genesis::Core ALIAS GenesisCore)

target_include_directories(GenesisCore
    PUBLIC  Include/
    PRIVATE Private/
)

target_link_libraries(GenesisCore
    PUBLIC  Genesis::External  # Only external deps
    PRIVATE                    # Nothing else
)
```

### 11.3 Dependency Linking Rules

| Target              | PUBLIC deps              | PRIVATE deps            |
|---------------------|--------------------------|-------------------------|
| Genesis::Core       | External                 | —                       |
| Genesis::Platform   | Genesis::Core            | SDL3 / Win32            |
| Genesis::JobSystem  | Genesis::Core            | —                       |
| Genesis::ECS        | Genesis::Core            | —                       |
| Genesis::Renderer   | Genesis::Core            | Vulkan, VMA             |
| Genesis::Asset      | Genesis::Core            | Genesis::Platform       |
| Genesis::Scene      | Genesis::Core, ::ECS     | Genesis::Asset, ::Physics, ::Gameplay |
| Genesis::Physics    | Genesis::Core, ::ECS, ::Scene, ::Gameplay | Genesis::JobSystem |
| Genesis::Gameplay   | Genesis::Core, ::ECS, ::Platform | —                    |
| Genesis::Runtime    | ALL Engine modules       | —                       |
| Sandbox             | Genesis::Runtime         | —                       |

### 11.4 Key CMake Policies

1. **C++20 standard** set globally, not per-target.
2. **Warnings as errors** in CI (optional locally).
3. **No GLOB for sources.** Every .cpp and .h is listed explicitly.
4. **Export compile_commands.json** for Cursor/clangd.
5. **Out-of-source builds only** (build/ directory).
6. **Precompiled headers** for Core (optional, measurable speedup).

---

## 12. Folder Structure

### Complete Production Layout

```
Genesis/
│
├── CMakeLists.txt                         # Root CMake
├── .cursorrules                           # Cursor AI context rules
├── .clang-format                          # Code formatting
├── .clang-tidy                            # Static analysis  
│
├── cmake/                                 # CMake infrastructure
│   ├── GenesisConfig.cmake
│   ├── GenesisDeps.cmake
│   └── GenesisModule.cmake
│
├── Docs/                                  # Architecture & design docs
│   ├── ARCHITECTURE.md                    # This file
│   ├── RT_SHADOWS_ARCHITECTURE.md         # Ray-traced shadows design
│   ├── ENGINE_RULES.md
│   ├── STYLE_GUIDE.md
│   ├── RENDERING_RULES.md
│   └── DEVELOPMENT_ROADMAP.md
│
├── Engine/                                # Engine source (LIBRARY)
│   ├── CMakeLists.txt
│   │
│   ├── Core/                              # Foundation layer
│   │   ├── CMakeLists.txt
│   │   ├── Include/Genesis/Core/          # PUBLIC headers
│   │   │   ├── Types.h
│   │   │   ├── Assert.h
│   │   │   ├── Result.h
│   │   │   ├── Memory/
│   │   │   │   ├── Allocator.h
│   │   │   │   ├── LinearAllocator.h
│   │   │   │   ├── PoolAllocator.h
│   │   │   │   ├── StackAllocator.h
│   │   │   │   └── FrameAllocator.h
│   │   │   ├── Math/
│   │   │   │   ├── Vec2.h
│   │   │   │   ├── Vec3.h
│   │   │   │   ├── Vec4.h
│   │   │   │   ├── Mat4x4.h
│   │   │   │   ├── Quat.h
│   │   │   │   └── MathCommon.h
│   │   │   ├── Containers/
│   │   │   │   ├── Array.h
│   │   │   │   ├── FixedArray.h
│   │   │   │   ├── HashMap.h
│   │   │   │   ├── SparseSet.h
│   │   │   │   └── RingBuffer.h
│   │   │   ├── String/
│   │   │   │   ├── StringView.h
│   │   │   │   ├── StringId.h
│   │   │   │   └── String.h
│   │   │   └── Log/
│   │   │       └── Log.h
│   │   └── Private/                       # PRIVATE implementation
│   │       ├── Memory/
│   │       ├── Math/
│   │       ├── Containers/
│   │       ├── String/
│   │       └── Log/
│   │
│   ├── Platform/
│   │   ├── CMakeLists.txt
│   │   ├── Include/Genesis/Platform/
│   │   │   ├── Platform.h
│   │   │   ├── Window.h
│   │   │   ├── Input.h
│   │   │   ├── FileSystem.h
│   │   │   ├── Timer.h
│   │   │   └── Threading.h
│   │   └── Private/
│   │       ├── Win32/                     # Platform-specific
│   │       └── SDL/
│   │
│   ├── JobSystem/
│   │   ├── CMakeLists.txt
│   │   ├── Include/Genesis/JobSystem/
│   │   │   ├── JobSystem.h
│   │   │   ├── Job.h
│   │   │   ├── Counter.h
│   │   │   └── ParallelFor.h
│   │   └── Private/
│   │       ├── WorkerThread.h
│   │       ├── WorkerThread.cpp
│   │       ├── WorkStealingQueue.h
│   │       └── WorkStealingQueue.cpp
│   │
│   ├── ECS/
│   │   ├── CMakeLists.txt
│   │   ├── Include/Genesis/ECS/
│   │   │   ├── Entity.h
│   │   │   ├── Registry.h
│   │   │   ├── Component.h
│   │   │   ├── System.h
│   │   │   ├── Query.h
│   │   │   ├── CommandBuffer.h
│   │   │   └── EventBus.h
│   │   └── Private/
│   │       ├── Archetype.h
│   │       ├── Archetype.cpp
│   │       ├── ChunkStorage.h
│   │       └── ChunkStorage.cpp
│   │
│   ├── Renderer/
│   │   ├── CMakeLists.txt
│   │   ├── Include/Genesis/Renderer/
│   │   │   ├── Renderer.h
│   │   │   ├── RHI.h
│   │   │   ├── FrameGraph.h
│   │   │   ├── ShaderSystem.h
│   │   │   ├── MaterialSystem.h
│   │   │   └── MeshSystem.h
│   │   └── Private/
│   │       ├── Vulkan/
│   │       │   ├── VulkanDevice.h / .cpp
│   │       │   ├── VulkanSwapchain.h / .cpp
│   │       │   ├── VulkanPipeline.h / .cpp
│   │       │   ├── VulkanDescriptors.h / .cpp
│   │       │   ├── VulkanCommands.h / .cpp
│   │       │   ├── VulkanMemory.h / .cpp
│   │       │   └── VulkanSync.h / .cpp
│   │       └── FrameGraph/
│   │           ├── FrameGraphBuilder.h / .cpp
│   │           └── FrameGraphExecutor.h / .cpp
│   │
│   ├── Asset/
│   │   ├── CMakeLists.txt
│   │   ├── Include/Genesis/Asset/
│   │   │   ├── AssetRegistry.h
│   │   │   ├── AssetHandle.h
│   │   │   ├── AssetLoader.h
│   │   │   └── AssetTypes.h
│   │   └── Private/
│   │
│   ├── Scene/
│   │   ├── CMakeLists.txt
│   │   ├── Include/Genesis/Scene/
│   │   │   ├── World.h
│   │   │   ├── TransformSystem.h
│   │   │   ├── Prefab.h
│   │   │   └── SceneManager.h
│   │   └── Private/
│   │
│   ├── Physics/
│   │   ├── CMakeLists.txt
│   │   ├── Include/Genesis/Physics/
│   │   │   ├── PhysicsComponents.h
│   │   │   ├── PhysicsBroadphase.h
│   │   │   ├── PhysicsNarrowphase.h
│   │   │   ├── PhysicsQueries.h
│   │   │   ├── PhysicsSystem.h
│   │   │   └── CharacterControllerSystem.h
│   │   └── Private/
│   │
│   ├── Gameplay/
│   │   ├── CMakeLists.txt
│   │   ├── Include/Genesis/Gameplay/
│   │   │   ├── GameplayWorld.h
│   │   │   ├── GameplaySystem.h
│   │   │   ├── GameplayComponents.h
│   │   │   ├── GameplayTag.h
│   │   │   ├── InputActionMap.h
│   │   │   ├── InputActionRuntime.h
│   │   │   ├── GameplayEventQueue.h
│   │   │   ├── AbilitySystem.h
│   │   │   └── GameplaySubsystemRegistry.h
│   │   └── Private/
│   │
│   └── Runtime/
│       ├── CMakeLists.txt
│       ├── Include/Genesis/Runtime/
│       │   ├── EngineContext.h
│       │   ├── EngineConfig.h
│       │   ├── MainLoop.h
│       │   └── ModuleManager.h
│       └── Private/
│
├── Editor/                                # Editor application
│   ├── CMakeLists.txt
│   ├── Include/Genesis/Editor/
│   └── Private/
│
├── Editor/Games/                          # Game projects
│   └── Sandbox/
│       ├── CMakeLists.txt
│       ├── Include/
│       └── Private/
│           └── Main.cpp                   # Entry point
│
├── External/                              # Third-party dependencies
│   ├── CMakeLists.txt
│   ├── vulkan/                            # Vulkan SDK headers/loader
│   ├── vma/                               # Vulkan Memory Allocator
│   ├── sdl3/                              # SDL3 (windowing)
│   ├── imgui/                             # Dear ImGui (editor)
│   ├── tracy/                             # Tracy profiler
│   ├── stb/                               # stb_image, etc.
│   ├── mimalloc/                          # Memory allocator backend
│   └── fmt/                               # fmtlib (formatting)
│
├── Tools/                                 # Offline tools
│   └── GenesisImporter/
│       ├── CMakeLists.txt
│       └── Main.cpp                       # Mesh import to GENA
│
└── build/                                 # Out-of-source build (git-ignored)
```

### Header Include Convention

```cpp
// Public API includes (from any module):
#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/Vec3.h>
#include <Genesis/ECS/Entity.h>
#include <Genesis/Renderer/Renderer.h>

// Private includes (only within same module):
#include "Vulkan/VulkanDevice.h"
#include "Archetype.h"
```

---

*This document is the single source of truth for Genesis Engine architecture. All implementation must conform to this design. Any deviation requires updating this document first.*
