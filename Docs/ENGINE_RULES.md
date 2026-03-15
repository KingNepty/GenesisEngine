# Genesis Engine — Rules & Constraints

> Version: 1.0.0  
> Status: Mandatory — All engine code MUST comply  
> Last Updated: 2026-02-28

---

## Purpose

This document defines the **non-negotiable rules** governing all Genesis Engine development. These rules prevent architectural drift, guarantee performance, and maintain long-term code quality. Violation of any rule requires explicit team review and documentation update BEFORE implementation.

---

## 1. Language & Standard

| Rule | Description |
|------|-------------|
| R-LANG-01 | C++20. No C++23 features until MSVC/Clang/GCC all support them. |
| R-LANG-02 | No exceptions. Compile with `-fno-exceptions` equivalent. Use `Result<T,E>` or error codes. |
| R-LANG-03 | No RTTI (`-fno-rtti`). Use engine type system if needed. |
| R-LANG-04 | No `dynamic_cast`. |
| R-LANG-05 | No `std::string`, `std::vector`, `std::unordered_map` in engine code. Use engine containers. |
| R-LANG-06 | STL algorithms (`<algorithm>`, `<numeric>`) are allowed when no engine equivalent exists. |
| R-LANG-07 | `constexpr` and `consteval` aggressively where possible. |
| R-LANG-08 | `[[nodiscard]]` on all functions returning error codes or important values. |
| R-LANG-09 | `[[likely]]` / `[[unlikely]]` on performance-critical branches. |

---

## 2. Architecture Rules

| Rule | Description |
|------|-------------|
| R-ARCH-01 | **No global state.** No singletons, no `static` mutable variables, no global constructors. |
| R-ARCH-02 | **No service locators.** All dependencies are passed explicitly via constructor or function parameter. |
| R-ARCH-03 | **Layer dependencies are strictly downward.** A module may only depend on modules in lower layers. See ARCHITECTURE.md §1. |
| R-ARCH-04 | **Layer 2 modules MUST NOT depend on each other.** Only Runtime (orchestrator) may compose them. |
| R-ARCH-05 | **Engine is independent from any game.** No game-specific code in Engine/. |
| R-ARCH-06 | **Renderer knows nothing about ECS.** Data flows: ECS → Runtime (extract) → Renderer (RenderList). |
| R-ARCH-07 | **Every module has Public (Include/) and Private (Private/) headers.** Only Public headers are visible to dependents. |
| R-ARCH-08 | **No circular dependencies.** Enforced by CMake target_link_libraries. |
| R-ARCH-09 | **All systems are constructed on the stack or via explicit allocator.** No hidden `new`. |
| R-ARCH-10 | **EngineContext is the sole system composition point.** Created in `main()`, passed by reference. |

---

## 3. Memory Rules

| Rule | Description |
|------|-------------|
| R-MEM-01 | **No hidden allocations in hot paths.** Frame update, rendering, physics — zero `malloc`/`new`. |
| R-MEM-02 | **All containers take `Allocator*`.** No default allocator. Always explicit. |
| R-MEM-03 | **Frame-temporary data uses FrameAllocator.** Reset at end of frame. Zero-cost dealloc. |
| R-MEM-04 | **Fixed-size objects use PoolAllocator.** Entities, components, jobs. |
| R-MEM-05 | **System allocator (malloc) is for startup/shutdown only.** Tagged and tracked in debug. |
| R-MEM-06 | **No `std::shared_ptr` in engine code.** Use explicit ownership, handles, or refcounted handles. |
| R-MEM-07 | **`std::unique_ptr` only for system-level RAII at init/shutdown.** Never in hot paths. |
| R-MEM-08 | **GPU memory managed exclusively through VMA.** No raw `vkAllocateMemory`. |
| R-MEM-09 | **Every allocation is tagged in debug builds** (category, file, line). Leak report at shutdown. |
| R-MEM-10 | **Stack allocations preferred for small temporary buffers** (`< 4KB`). Use `alloca` equivalent or fixed arrays. |

---

## 4. Performance Rules

| Rule | Description |
|------|-------------|
| R-PERF-01 | **Data-oriented design.** Struct-of-Arrays preferred. Organize data by access pattern, not by object. |
| R-PERF-02 | **Cache-friendly iteration.** Contiguous memory. No pointer chasing in hot loops. |
| R-PERF-03 | **Minimal virtual calls in critical paths.** No vtable in components, jobs, or per-frame iteration. |
| R-PERF-04 | **Hot/cold data separation.** Rarely accessed fields in separate struct/array. |
| R-PERF-05 | **Batch processing.** Process arrays of data, not individual objects. |
| R-PERF-06 | **SIMD for math operations.** Vec3/Vec4/Mat4x4/Quat use SSE/AVX intrinsics. |
| R-PERF-07 | **Zero-cost abstractions.** If an abstraction adds runtime overhead vs hand-written code, it's rejected. |
| R-PERF-08 | **Profile before optimizing.** Tracy instrumentation on all systems. Data-driven decisions. |
| R-PERF-09 | **16KB archetype chunk size.** ECS storage designed to fit L1 cache. |
| R-PERF-10 | **Lock-free data structures** in job system. No mutexes in work-stealing queues. |
| R-PERF-11 | **Avoid branch-heavy code in inner loops.** Prefer branchless techniques, lookup tables, or SoA filtering. |

---

## 5. Thread Safety Rules

| Rule | Description |
|------|-------------|
| R-THREAD-01 | **No mutable global state** = no shared-nothing threading bugs. |
| R-THREAD-02 | **ECS systems declare read/write access.** Scheduler auto-parallelizes non-conflicting systems. |
| R-THREAD-03 | **Structural ECS changes are deferred.** CommandBuffer pattern: enqueue during parallel execution, apply sequentially. |
| R-THREAD-04 | **Job system uses atomic counters** for synchronization. No condition variables in hot paths. |
| R-THREAD-05 | **Work-stealing queues are lock-free** (Chase-Lev algorithm). |
| R-THREAD-06 | **Renderer command buffers** are recorded in parallel (one per render pass). Submission is single-threaded. |
| R-THREAD-07 | **Asset loading is async.** I/O thread reads, job system processes, main thread integrates. |
| R-THREAD-08 | **No `std::mutex` in per-frame code.** If you need synchronization, use atomics or redesign data flow. |
| R-THREAD-09 | **Thread-local storage** allowed only for per-worker scratch buffers (e.g., job system local allocator). |
| R-THREAD-10 | **Main thread owns GPU submission and window events.** No Vulkan calls from workers. |

---

## 6. API Design Rules

| Rule | Description |
|------|-------------|
| R-API-01 | **Public headers in `Include/Genesis/<Module>/`.** This is the only API games/modules see. |
| R-API-02 | **PIMPL or opaque handles** to hide implementation details from public API. |
| R-API-03 | **No Vulkan types in public Renderer API.** All behind `RHI` abstraction. |
| R-API-04 | **Functions over methods** for stateless operations. Methods only when state is involved. |
| R-API-05 | **`[[nodiscard]]`** on all Result-returning and handle-returning functions. |
| R-API-06 | **`Span<T>` (non-owning view) for array parameters.** Never `const std::vector<T>&`. |
| R-API-07 | **Structs with designated initializers** for complex function parameters. No 5+ parameter functions. |
| R-API-08 | **Initialize/Shutdown pairs** for all systems. Constructor does nothing except store injected deps. |
| R-API-09 | **No default parameters in public API.** Use overloads or config structs for clarity. |
| R-API-10 | **`StringView` for string parameters**, not `const char*` or `std::string`. |

---

## 7. Rendering Rules

| Rule | Description |
|------|-------------|
| R-RENDER-01 | **Vulkan is the sole graphics API.** No OpenGL, no DirectX. |
| R-RENDER-02 | **Frame graph architecture.** Render passes declared, compiled, then executed. Auto-barrier insertion. |
| R-RENDER-03 | **Triple buffering** (3 frames in flight). |
| R-RENDER-04 | **Bindless descriptors** for textures and buffers. One global descriptor set per frame. |
| R-RENDER-05 | **Zero allocations during rendering.** All command buffers from pools. All descriptors pre-allocated. |
| R-RENDER-06 | **All GPU resources RAII-managed.** VulkanBuffer, VulkanImage, etc. wrap raw handles. |
| R-RENDER-07 | **Pipeline state objects cached.** Hash-based lookup, async compilation for non-blocking startup. |
| R-RENDER-08 | **Column-major matrices, right-handed coordinate system.** Consistent with Vulkan clip space. |
| R-RENDER-09 | **Shader reflection** to auto-generate pipeline layouts and descriptor set layouts. |
| R-RENDER-10 | **Transfer queue** for async GPU uploads. Separate from graphics queue. |
| R-RENDER-11 | **Indirect rendering** for draw call batching where supported. |

See [RENDERING_RULES.md](RENDERING_RULES.md) for full Vulkan architecture.

---

## 8. Build Rules

| Rule | Description |
|------|-------------|
| R-BUILD-01 | **CMake is the sole build system.** No MSBuild-only features. |
| R-BUILD-02 | **Every module is a STATIC library** with `Genesis::` alias. |
| R-BUILD-03 | **No GLOB for source files.** Every .cpp and .h listed explicitly in CMakeLists.txt. |
| R-BUILD-04 | **`compile_commands.json` exported** for Cursor/clangd. |
| R-BUILD-05 | **Out-of-source builds only.** `build/` directory, git-ignored. |
| R-BUILD-06 | **CMake `target_link_libraries` enforces layer boundaries.** A module can only link what its layer allows. |
| R-BUILD-07 | **C++20 set once at project level.** Not per-target. |
| R-BUILD-08 | **Warnings treated as errors in CI.** `-Wall -Wextra -Werror` / `/W4 /WX`. |
| R-BUILD-09 | **External deps in `External/`.** Vendored, version-pinned. No system installs required except Vulkan SDK. |

---

## 9. File & Code Organization Rules

| Rule | Description |
|------|-------------|
| R-FILE-01 | **One class/struct per file** (major types). Small related types may share a file. |
| R-FILE-02 | **Header and source file names match the primary type.** `LinearAllocator.h` → `LinearAllocator.cpp`. |
| R-FILE-03 | **`#pragma once`** for include guards. |
| R-FILE-04 | **Include order**: 1) Matching header, 2) Engine headers, 3) External headers, 4) Standard headers. |
| R-FILE-05 | **No implementation in headers** except templates and trivial inline functions. |
| R-FILE-06 | **Max 800 lines per source file.** Split if larger. |
| R-FILE-07 | **No `using namespace` in headers.** Allowed in .cpp files within function scope only. |

---

## 10. Ownership & Lifetime Rules

| Rule | Description |
|------|-------------|
| R-OWN-01 | **Explicit ownership.** Every resource has exactly one owner. Documented in comments if non-obvious. |
| R-OWN-02 | **RAII for all resources.** GPU handles, file handles, OS handles — destructor cleans up. |
| R-OWN-03 | **Handles for shared access.** `AssetHandle<T>`, `Entity`, `GPUBufferHandle` — never raw pointers across system boundaries. |
| R-OWN-04 | **Constructor injection** for system dependencies. No `Init()` that discovers its own deps. |
| R-OWN-05 | **Shutdown in reverse init order.** Enforced by `EngineContext` destruction order. |
| R-OWN-06 | **No dangling references.** Generational indices catch use-after-destroy. Handles validate on access. |

---

## 11. Documentation Rules

| Rule | Description |
|------|-------------|
| R-DOC-01 | **Every public header has a file-level doc comment** explaining the module's purpose. |
| R-DOC-02 | **Every public function/struct has a doc comment** with brief description and parameter docs. |
| R-DOC-03 | **Architecture changes update ARCHITECTURE.md FIRST**, then implementation. |
| R-DOC-04 | **`// TODO(name):` format** for todos with owner. No anonymous TODOs. |
| R-DOC-05 | **`// PERF:` prefix** for performance-related comments. |
| R-DOC-06 | **`// HACK:` prefix** for workarounds that should be fixed later. |

---

## 12. Rules Enforcement Mechanisms

| Mechanism | What It Catches |
|-----------|-----------------|
| CMake `target_link_libraries` | Prevents wrong layer dependencies at link time |
| IWYU (Include-What-You-Use) | Prevents header dependency creep |
| Clang-Tidy checks | Naming, modern C++, performance anti-patterns |
| `.cursorrules` | AI assistant generates conforming code |
| Code review checklist | Manual check against this document |
| CI/CD pipeline | Builds, tests, static analysis on every commit |
| Debug allocator tracking | Catches leaks, hot-path allocations, wrong allocator usage |
| Tracy profiler | Catches performance regressions |

---

## Quick Reference — What NOT to Do

```cpp
// ❌ WRONG: Global state
static Renderer* g_renderer = nullptr;

// ✅ RIGHT: Dependency injection
void RenderSystem(const Renderer& renderer, const RenderList& list);

// ❌ WRONG: Hidden allocation in hot path
void Update() {
    auto* data = new RenderData();  // malloc in hot path!
}

// ✅ RIGHT: Frame allocator
void Update(FrameAllocator& frameAlloc) {
    auto* data = frameAlloc.New<RenderData>();  // O(1) bump, reset at frame end
}

// ❌ WRONG: Pointer chasing
struct Entity { Component* components[16]; };  // scattered memory

// ✅ RIGHT: SoA archetype storage
struct TransformArray { Vec3* positions; Quat* rotations; Vec3* scales; };

// ❌ WRONG: Virtual calls in hot loop
for (auto* obj : objects) obj->Update(dt);  // vtable indirection

// ✅ RIGHT: System processes flat arrays
void MovementSystem(Span<const Velocity> vel, Span<Transform> xform, f32 dt);

// ❌ WRONG: std containers in engine
std::vector<Mesh> meshes;
std::unordered_map<StringId, Material> materials;

// ✅ RIGHT: Engine containers with explicit allocator
Array<Mesh> meshes(&poolAlloc);
HashMap<StringId, Material> materials(&systemAlloc);

// ❌ WRONG: Exceptions
try { file.Open(path); } catch (...) { }

// ✅ RIGHT: Result type
Result<FileHandle, FileError> result = file.Open(path);
if (result.IsError()) { GEN_LOG_ERROR("..."); return; }
```

---

## Console Text Encoding (Prevention)

All console-facing text must use ASCII-only characters:

- Allowed in `GEN_LOG_*`, `printf`/`fprintf`, assert/fatal messages, and CLI output: `A-Z`, `a-z`, `0-9`, spaces, standard ASCII punctuation.
- Avoid Unicode symbols in runtime output (for example `—`, `→`, `←`, `•`, box-drawing characters).
- Use ASCII replacements: `-`, `->`, `<-`, `*`, `=`.

Reason: Windows terminals and redirected logs can render Unicode as mojibake (for example `ÔòÉ...`), which hurts debugging and CI log readability.

---

*This document is law. When in doubt, follow these rules. When rules conflict with each other, performance rules win in hot paths, safety rules win everywhere else.*