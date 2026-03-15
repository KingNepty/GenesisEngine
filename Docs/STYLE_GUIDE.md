# Genesis Engine — Style Guide

> Version: 1.0.0  
> Status: Mandatory  
> Last Updated: 2026-02-28

---

## 1. Naming Conventions

### 1.1 Types

| Kind | Convention | Example |
|------|-----------|---------|
| Class / Struct | PascalCase | `LinearAllocator`, `RenderPass`, `PhysicsWorld` |
| Enum | PascalCase | `LoadState`, `BufferUsage` |
| Enum values | PascalCase | `LoadState::Loading`, `BufferUsage::Vertex` |
| Template params | PascalCase, single letter or descriptive | `T`, `TComponent`, `TAllocator` |
| Concept | PascalCase with adjective | `Sortable`, `Hashable`, `IsComponent` |
| Typedef / Using | PascalCase | `using EntityId = u32;` |

### 1.2 Functions & Methods

| Kind | Convention | Example |
|------|-----------|---------|
| Free functions | PascalCase | `CalculateWorldMatrix()`, `HashString()` |
| Methods | PascalCase | `entity.GetComponent<T>()`, `allocator.Allocate()` |
| Getters | `Get` prefix (only if ambiguous) | `GetPosition()`, but `Position()` if unambiguous |
| Setters | `Set` prefix | `SetPosition()` |
| Bool-returning | `Is`/`Has`/`Can`/`Should` prefix | `IsValid()`, `HasComponent<T>()` |
| Factory | `Create` prefix | `CreateWindow()`, `CreatePipeline()` |
| Init/Shutdown | Exact names | `Initialize()`, `Shutdown()` |

### 1.3 Variables

| Kind | Convention | Example |
|------|-----------|---------|
| Local variables | camelCase | `frameCount`, `deltaTime`, `meshHandle` |
| Function params | camelCase | `void Submit(const RenderList& renderList)` |
| Member variables | camelCase with `m_` prefix | `m_allocator`, `m_frameIndex`, `m_isInitialized` |
| Static members | camelCase with `s_` prefix | `s_maxEntities` (but avoid statics — see rules) |
| Constants | `k` prefix + PascalCase | `kMaxFramesInFlight`, `kChunkSize` |
| Global constants | `k` prefix + PascalCase | `constexpr u32 kMaxEntities = 1'000'000;` |
| Compile-time | ALL_CAPS only for macros | See macros below. Constants use `k` prefix. |

### 1.4 Macros

| Kind | Convention | Example |
|------|-----------|---------|
| All macros | `GEN_` prefix + ALL_CAPS | `GEN_ASSERT`, `GEN_LOG_INFO`, `GEN_PROFILE_SCOPE` |
| Platform detection | `GEN_PLATFORM_WINDOWS`, `GEN_PLATFORM_LINUX` |
| Feature toggles | `GEN_ENABLE_PROFILING`, `GEN_ENABLE_VALIDATION` |
| Build config | `GEN_DEBUG`, `GEN_RELEASE`, `GEN_SHIPPING` |

### 1.5 Files & Directories

| Kind | Convention | Example |
|------|-----------|---------|
| Header files | PascalCase `.h` | `LinearAllocator.h`, `Vec3.h`, `Entity.h` |
| Source files | PascalCase `.cpp` | `LinearAllocator.cpp`, `VulkanDevice.cpp` |
| Directories | PascalCase | `Engine/Core/Memory/`, `Engine/Renderer/Vulkan/` |
| CMake files | Standard names | `CMakeLists.txt`, `GenesisConfig.cmake` |
| Documentation | ALL_CAPS `.md` | `ARCHITECTURE.md`, `ENGINE_RULES.md` |

### 1.6 Namespaces

```cpp
namespace Genesis {           // Top-level engine namespace
namespace Core { }            // Foundation types
namespace ECS { }             // Entity-Component-System
namespace Render { }          // Renderer
namespace Platform { }        // Platform abstraction
namespace Jobs { }            // Job system
namespace Scene { }           // Scene management
namespace Physics { }         // Physics
namespace Asset { }           // Asset system
}

// Nested namespaces: C++17/20 style
namespace Genesis::Core::Memory {
    class LinearAllocator { ... };
}

// Game code: separate top-level namespace
namespace Sandbox { }
namespace MyRPG { }
```

---

## 2. Code Formatting

### 2.1 Braces

**Allman style** for all blocks:

```cpp
// Functions
void Update(f32 deltaTime)
{
    if (deltaTime > 0.0f)
    {
        // ...
    }
    else
    {
        // ...
    }
}

// Classes
class Renderer
{
public:
    void Initialize(const RendererDesc& desc);
    void Shutdown();

private:
    VulkanDevice m_device;
};

// Namespaces: NO indentation inside namespace
namespace Genesis::Core
{

class LinearAllocator
{
    // ...
};

} // namespace Genesis::Core
```

### 2.2 Indentation

- **4 spaces.** No tabs.
- Namespace contents are NOT indented.
- `public:`/`private:`/`protected:` are NOT indented relative to class.
- Member definitions indent 1 level from access specifier.

### 2.3 Line Length

- **120 characters maximum.**
- Break long function signatures after return type:

```cpp
[[nodiscard]] Result<GPUBufferHandle, RenderError>
CreateBuffer(const BufferDesc& desc, Allocator* allocator);
```

### 2.4 Spacing

```cpp
// Operators: spaces around binary operators
u32 result = a + b * c;
bool isValid = (count > 0) && (index < max);

// No space before parens in function calls
DoSomething(arg1, arg2);

// Space after keywords
if (condition)
for (u32 i = 0; i < count; ++i)
while (running)

// No space inside parens
DoSomething(arg);      // ✅
DoSomething( arg );    // ❌

// Pointer/reference: attached to type
void* ptr;             // ✅
const Vec3& position;  // ✅
void *ptr;             // ❌
const Vec3 &position;  // ❌
```

---

## 3. Header File Template

```cpp
#pragma once

/// @file LinearAllocator.h
/// @brief Fast bump allocator for frame-temporary allocations.
/// @details Allocates by advancing a pointer. All allocations freed at once
///          via Reset(). Thread-safe only if each thread has its own instance.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Memory/Allocator.h>

namespace Genesis::Core::Memory
{

/// @brief Linear (bump) allocator for temporary allocations.
/// 
/// Allocates contiguously from a pre-allocated buffer. Individual
/// deallocations are not supported — call Reset() to free everything.
///
/// @note Not thread-safe. Use one per thread or protect externally.
class LinearAllocator final : public Allocator
{
public:
    /// @brief Constructs a linear allocator over an existing buffer.
    /// @param buffer Start of the memory region.
    /// @param capacity Size of the memory region in bytes.
    explicit LinearAllocator(void* buffer, usize capacity);

    // Non-copyable, non-movable
    LinearAllocator(const LinearAllocator&) = delete;
    LinearAllocator& operator=(const LinearAllocator&) = delete;
    LinearAllocator(LinearAllocator&&) = delete;
    LinearAllocator& operator=(LinearAllocator&&) = delete;

    ~LinearAllocator() override = default;

    /// @brief Allocates `size` bytes with given alignment.
    /// @param size Number of bytes to allocate.
    /// @param alignment Required alignment (must be power of 2).
    /// @return Pointer to allocated memory, or nullptr if out of space.
    [[nodiscard]] void* Allocate(usize size, usize alignment) override;

    /// @brief No-op for linear allocator. Use Reset() instead.
    void Deallocate(void* ptr) override;

    /// @brief Resets allocator to start. All previous allocations invalidated.
    void Reset() override;

    /// @brief Returns bytes currently allocated.
    [[nodiscard]] usize GetUsedBytes() const;

    /// @brief Returns total capacity in bytes.
    [[nodiscard]] usize GetCapacity() const;

private:
    u8*   m_buffer   = nullptr;
    usize m_capacity = 0;
    usize m_offset   = 0;
};

} // namespace Genesis::Core::Memory
```

---

## 4. Source File Template

```cpp
/// @file LinearAllocator.cpp
/// @brief Implementation of LinearAllocator.

#include <Genesis/Core/Memory/LinearAllocator.h>  // 1. Matching header
#include <Genesis/Core/Assert.h>                   // 2. Engine headers
#include <Genesis/Core/Math/MathCommon.h>

// 3. External headers (if any)
// 4. Standard headers (if any)
#include <cstring>

namespace Genesis::Core::Memory
{

LinearAllocator::LinearAllocator(void* buffer, usize capacity)
    : m_buffer(static_cast<u8*>(buffer))
    , m_capacity(capacity)
    , m_offset(0)
{
    GEN_ASSERT(buffer != nullptr, "LinearAllocator: null buffer");
    GEN_ASSERT(capacity > 0, "LinearAllocator: zero capacity");
}

[[nodiscard]] void* LinearAllocator::Allocate(usize size, usize alignment)
{
    GEN_ASSERT(IsPowerOfTwo(alignment), "Alignment must be power of 2");

    usize aligned = AlignUp(m_offset, alignment);
    if (aligned + size > m_capacity) [[unlikely]]
    {
        GEN_ASSERT(false, "LinearAllocator: out of memory ({}/{} bytes)", aligned + size, m_capacity);
        return nullptr;
    }

    void* ptr = m_buffer + aligned;
    m_offset = aligned + size;
    return ptr;
}

void LinearAllocator::Deallocate([[maybe_unused]] void* ptr)
{
    // No-op. Use Reset() to free all allocations.
}

void LinearAllocator::Reset()
{
    m_offset = 0;
}

[[nodiscard]] usize LinearAllocator::GetUsedBytes() const
{
    return m_offset;
}

[[nodiscard]] usize LinearAllocator::GetCapacity() const
{
    return m_capacity;
}

} // namespace Genesis::Core::Memory
```

---

## 5. Include Order (strictly enforced)

```cpp
// 1. Matching header (the .h this .cpp implements)
#include <Genesis/Core/Memory/LinearAllocator.h>

// 2. Engine headers (alphabetical within group)
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Types.h>
#include <Genesis/ECS/Entity.h>

// 3. External library headers
#include <vulkan/vulkan.h>
#include <SDL3/SDL.h>

// 4. C++ standard library headers
#include <algorithm>
#include <cstring>
#include <span>
```

Blank line between each group. Alphabetical within each group.

---

## 6. Struct & Class Design

### 6.1 POD Components (ECS)

```cpp
// Components are plain data. No constructors, no destructors, no methods.
struct Transform
{
    Vec3 position = Vec3::Zero();
    Quat rotation = Quat::Identity();
    Vec3 scale    = Vec3::One();
    u32  parentIndex = kInvalidIndex;
};

struct Velocity
{
    Vec3 linear  = Vec3::Zero();
    Vec3 angular = Vec3::Zero();
};

// Tag components (zero-size, archetype filter only)
struct IsStatic {};
struct IsVisible {};
```

### 6.2 System Classes

```cpp
class PhysicsWorld
{
public:
    // Constructor: receive dependencies, store them. Do NOT initialize.
    explicit PhysicsWorld(Allocator* allocator, Jobs::JobSystem* jobSystem);

    // Lifecycle
    void Initialize(const PhysicsConfig& config);
    void Shutdown();

    // Per-frame
    void Step(f32 fixedDeltaTime);

    // Queries
    [[nodiscard]] bool Raycast(const Ray& ray, HitResult& outHit) const;

    // Non-copyable
    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;

private:
    Allocator*        m_allocator  = nullptr;
    Jobs::JobSystem*  m_jobSystem  = nullptr;
    // ... internal state ...
};
```

### 6.3 Config Structs (Desc pattern)

```cpp
// Use "Desc" suffix for creation parameters
struct WindowDesc
{
    u32         width  = 1280;
    u32         height = 720;
    StringView  title  = "Genesis";
    bool        fullscreen = false;
    bool        resizable  = true;
};

struct RendererDesc
{
    WindowHandle    window;
    bool            vsync = true;
    u32             maxFramesInFlight = 3;
    bool            enableValidation = true;  // Debug only
};

// Usage with designated initializers:
WindowDesc desc{
    .width = 1920,
    .height = 1080,
    .title = "My Game",
    .fullscreen = false,
};
```

---

## 7. Error Handling

### 7.1 Result Type

```cpp
// Similar to Rust's Result<T, E>
template<typename T, typename E>
class Result
{
public:
    [[nodiscard]] bool IsOk() const;
    [[nodiscard]] bool IsError() const;
    [[nodiscard]] T&       Value();
    [[nodiscard]] const T& Value() const;
    [[nodiscard]] E&       Error();
    [[nodiscard]] const E& Error() const;

    static Result Ok(T value);
    static Result Err(E error);
};

// Engine error types (per-module):
enum class FileError : u8
{
    NotFound,
    AccessDenied,
    ReadFailed,
    WriteFailed,
};

enum class RenderError : u8
{
    DeviceLost,
    OutOfMemory,
    InvalidShader,
    SwapchainOutOfDate,
};
```

### 7.2 Assert Macros

```cpp
// Debug-only (stripped in Release/Shipping)
GEN_ASSERT(condition, "message with {} formatting", args...);

// Always active (even in Shipping)
GEN_VERIFY(condition, "critical invariant violated");

// Immediately terminate
GEN_FATAL("unrecoverable error: {}", reason);

// Unreachable code marker
GEN_UNREACHABLE();
```

---

## 8. Type Aliases

All engine code uses these instead of built-in types:

```cpp
// Engine/Core/Include/Genesis/Core/Types.h
namespace Genesis
{

using u8    = uint8_t;
using u16   = uint16_t;
using u32   = uint32_t;
using u64   = uint64_t;
using i8    = int8_t;
using i16   = int16_t;
using i32   = int32_t;
using i64   = int64_t;
using f32   = float;
using f64   = double;
using usize = size_t;
using isize = ptrdiff_t;

constexpr u32 kInvalidIndex = ~u32(0);  // 0xFFFFFFFF

} // namespace Genesis
```

---

## 9. Const Correctness

```cpp
// Pass by const reference for read-only access
void Render(const RenderList& list);

// Non-const reference for mutation
void Update(Transform& transform, f32 dt);

// Const methods when they don't modify state
[[nodiscard]] Vec3 GetPosition() const;

// Const pointers for non-owning, read-only views
void ProcessMeshes(const Mesh* meshes, u32 count);

// Span for array views (preferred over pointer + count)
void ProcessMeshes(Span<const Mesh> meshes);
```

---

## 10. Comments

```cpp
/// @brief Brief description (Doxygen-style for public API).
/// @param desc Configuration parameters for the renderer.
/// @return Result containing renderer handle or error code.
[[nodiscard]] Result<RendererHandle, RenderError>
CreateRenderer(const RendererDesc& desc);

// Single-line comments for implementation notes
u32 count = 0;  // Number of active entities this frame

// PERF: This loop is vectorized by MSVC. Do not add branches.
for (u32 i = 0; i < count; ++i)
{
    positions[i] += velocities[i] * dt;
}

// TODO(jsmith): Replace with SIMD batch transform
// HACK: Working around driver bug on AMD RX 7900 XT
// FIXME: This will break if count > 65535
```

---

## 11. clang-format Configuration

```yaml
# Place as .clang-format in project root
BasedOnStyle: Microsoft
IndentWidth: 4
TabWidth: 4
UseTab: Never
ColumnLimit: 120
BreakBeforeBraces: Allman
AllowShortFunctionsOnASingleLine: Inline
AllowShortIfStatementsOnASingleLine: Never
AllowShortLoopsOnASingleLine: false
AlignAfterOpenBracket: Align
AlignConsecutiveAssignments: false
AlignConsecutiveDeclarations: false
AlignOperands: true
AlwaysBreakTemplateDeclarations: Yes
BinPackArguments: false
BinPackParameters: false
BreakConstructorInitializers: BeforeComma
ConstructorInitializerIndentWidth: 4
Cpp11BracedListStyle: true
DerivePointerAlignment: false
PointerAlignment: Left
NamespaceIndentation: None
SortIncludes: true
IncludeBlocks: Regroup
SpaceAfterCStyleCast: false
SpaceBeforeParens: ControlStatements
SpacesInAngles: false
```

---

## 12. clang-tidy Configuration

Key checks to enable:

```yaml
# .clang-tidy
Checks: >
  -*,
  bugprone-*,
  cppcoreguidelines-avoid-goto,
  cppcoreguidelines-init-variables,
  cppcoreguidelines-pro-type-static-cast-downcast,
  misc-misplaced-const,
  misc-redundant-expression,
  modernize-use-auto,
  modernize-use-nullptr,
  modernize-use-override,
  modernize-use-using,
  performance-*,
  readability-braces-around-statements,
  readability-const-return-type,
  readability-identifier-naming,
  readability-magic-numbers,
  readability-redundant-string-cstr,

CheckOptions:
  - { key: readability-identifier-naming.ClassCase,          value: CamelCase }
  - { key: readability-identifier-naming.StructCase,         value: CamelCase }
  - { key: readability-identifier-naming.FunctionCase,       value: CamelCase }
  - { key: readability-identifier-naming.MethodCase,         value: CamelCase }
  - { key: readability-identifier-naming.VariableCase,       value: camelCase }
  - { key: readability-identifier-naming.MemberPrefix,       value: m_ }
  - { key: readability-identifier-naming.ConstantPrefix,     value: k }
  - { key: readability-identifier-naming.ConstantCase,       value: CamelCase }
  - { key: readability-identifier-naming.EnumConstantCase,   value: CamelCase }
  - { key: readability-identifier-naming.NamespaceCase,      value: CamelCase }
  - { key: readability-identifier-naming.MacroDefinitionCase, value: UPPER_CASE }
  - { key: readability-identifier-naming.MacroDefinitionPrefix, value: GEN_ }
```

---

*Consistent style is not aesthetic preference — it's engineering discipline. Every file in Genesis looks like it was written by one person.*
