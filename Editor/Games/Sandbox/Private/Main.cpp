/// @file Main.cpp
/// @brief Sandbox game entry point.
/// @details Minimal testbed for Genesis Engine development.
///          Phase 1: Validates core types, assertions, Result, and allocators.
///          Phase 2: Validates containers and string types.
///          Phase 3: Validates logging and math types.
///          Phase 4: Validates platform abstraction (window, input, timer, filesystem, threading).
///          Phase 10: Validates ECS core (entities, archetypes, registry, queries, systems).

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Result.h>
#include <Genesis/Core/Math/MathCommon.h>
#include <Genesis/Core/Math/Vec2.h>
#include <Genesis/Core/Math/Vec3.h>
#include <Genesis/Core/Math/Vec4.h>
#include <Genesis/Core/Math/Mat4x4.h>
#include <Genesis/Core/Math/Quat.h>
#include <Genesis/Core/Math/Ray.h>
#include <Genesis/Core/Math/Plane.h>
#include <Genesis/Core/Math/AABB.h>
#include <Genesis/Core/Math/Frustum.h>
#include <Genesis/Core/Log/Log.h>
#include <Genesis/Core/Memory/Allocator.h>
#include <Genesis/Core/Memory/LinearAllocator.h>
#include <Genesis/Core/Memory/StackAllocator.h>
#include <Genesis/Core/Memory/PoolAllocator.h>
#include <Genesis/Core/Memory/FrameAllocator.h>
#include <Genesis/Core/Memory/SystemAllocator.h>
#include <Genesis/Core/Containers/Span.h>
#include <Genesis/Core/Containers/FixedArray.h>
#include <Genesis/Core/Containers/Array.h>
#include <Genesis/Core/Containers/Hash.h>
#include <Genesis/Core/Containers/HashMap.h>
#include <Genesis/Core/Containers/SparseSet.h>
#include <Genesis/Core/Containers/RingBuffer.h>
#include <Genesis/Core/String/StringView.h>
#include <Genesis/Core/String/StringId.h>
#include <Genesis/Core/String/String.h>
#include <Genesis/Platform/Timer.h>
#include <Genesis/Platform/Threading.h>
#include <Genesis/Platform/FileSystem.h>
#include <Genesis/Platform/Window.h>
#include <Genesis/Platform/Input.h>
#include <Genesis/Platform/Platform.h>
#include <Genesis/Renderer/Renderer.h>
#include <Genesis/ECS/Entity.h>
#include <Genesis/ECS/ComponentInfo.h>
#include <Genesis/ECS/Archetype.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/ECS/CommandBuffer.h>
#include <Genesis/ECS/System.h>
#include <Genesis/ECS/SystemScheduler.h>
#include <Genesis/JobSystem/JobSystem.h>
#include <Genesis/Runtime/EngineConfig.h>
#include <Genesis/Runtime/EngineContext.h>
#include <Genesis/Runtime/MainLoop.h>
#include <Genesis/Runtime/ModuleManager.h>
#include <Genesis/Runtime/RenderPrepSystem.h>
#include <Genesis/Runtime/FlyCamera.h>
#include <Genesis/Scene/CameraComponent.h>
#include <Genesis/Scene/CameraSystem.h>
#include <Genesis/Scene/World.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Scene/AnimatorSystem.h>
#include <Genesis/Scene/AnimationSystem.h>
#include <Genesis/Scene/Prefab.h>
#include <Genesis/Scene/SceneSerializer.h>
#include <Genesis/Scene/SceneManager.h>

#include <cstdio>
#include <cstring>

// ── Test Helpers ────────────────────────────────────────────────────────────

using namespace Genesis;
using namespace Genesis::Core::Memory;

enum class TestError : u8
{
    NotFound,
    InvalidData,
};

static void TestTypes()
{
    std::printf("  [Types] sizeof(u8)=%zu, sizeof(u32)=%zu, sizeof(u64)=%zu\n",
        sizeof(u8), sizeof(u32), sizeof(u64));
    std::printf("  [Types] sizeof(f32)=%zu, sizeof(f64)=%zu\n",
        sizeof(f32), sizeof(f64));
    std::printf("  [Types] sizeof(usize)=%zu, sizeof(isize)=%zu\n",
        sizeof(usize), sizeof(isize));
    std::printf("  [Types] kInvalidIndex=0x%X\n", kInvalidIndex);

    GEN_ASSERT(sizeof(u8)  == 1, "u8 size mismatch");
    GEN_ASSERT(sizeof(u16) == 2, "u16 size mismatch");
    GEN_ASSERT(sizeof(u32) == 4, "u32 size mismatch");
    GEN_ASSERT(sizeof(u64) == 8, "u64 size mismatch");
    GEN_ASSERT(sizeof(f32) == 4, "f32 size mismatch");
    GEN_ASSERT(sizeof(f64) == 8, "f64 size mismatch");

    std::printf("  [Types] PASSED\n");
}

static void TestMathCommon()
{
    GEN_ASSERT(AlignUp(0, 16) == 0, "AlignUp(0, 16)");
    GEN_ASSERT(AlignUp(1, 16) == 16, "AlignUp(1, 16)");
    GEN_ASSERT(AlignUp(16, 16) == 16, "AlignUp(16, 16)");
    GEN_ASSERT(AlignUp(17, 16) == 32, "AlignUp(17, 16)");

    GEN_ASSERT(IsPowerOfTwo(1), "IsPowerOfTwo(1)");
    GEN_ASSERT(IsPowerOfTwo(2), "IsPowerOfTwo(2)");
    GEN_ASSERT(IsPowerOfTwo(256), "IsPowerOfTwo(256)");
    GEN_ASSERT(!IsPowerOfTwo(0), "!IsPowerOfTwo(0)");
    GEN_ASSERT(!IsPowerOfTwo(3), "!IsPowerOfTwo(3)");

    GEN_ASSERT(NextPowerOfTwo(0) == 1, "NextPowerOfTwo(0)");
    GEN_ASSERT(NextPowerOfTwo(3) == 4, "NextPowerOfTwo(3)");
    GEN_ASSERT(NextPowerOfTwo(16) == 16, "NextPowerOfTwo(16)");

    std::printf("  [MathCommon] PASSED\n");
}

static void TestResult()
{
    auto ok = Result<u32, TestError>::Ok(42);
    GEN_ASSERT(ok.IsOk(), "Result should be Ok");
    GEN_ASSERT(!ok.IsError(), "Result should not be Error");
    GEN_ASSERT(ok.Value() == 42, "Result value mismatch");

    auto err = Result<u32, TestError>::Err(TestError::NotFound);
    GEN_ASSERT(!err.IsOk(), "Result should not be Ok");
    GEN_ASSERT(err.IsError(), "Result should be Error");
    GEN_ASSERT(err.Error() == TestError::NotFound, "Result error mismatch");

    GEN_ASSERT(err.ValueOr(99) == 99, "ValueOr should return default");
    GEN_ASSERT(ok.ValueOr(99) == 42, "ValueOr should return value");

    auto voidOk = Result<void, TestError>::Ok();
    GEN_ASSERT(voidOk.IsOk(), "void Result should be Ok");

    auto voidErr = Result<void, TestError>::Err(TestError::InvalidData);
    GEN_ASSERT(voidErr.IsError(), "void Result should be Error");

    std::printf("  [Result] PASSED\n");
}

static void TestLinearAllocator()
{
    constexpr usize kCapacity = 1024;
    alignas(16) u8 buffer[kCapacity];

    LinearAllocator alloc(buffer, kCapacity);
    GEN_ASSERT(alloc.GetAllocatedBytes() == 0, "Should start empty");
    GEN_ASSERT(alloc.GetCapacity() == kCapacity, "Capacity mismatch");

    void* p1 = alloc.Allocate(64, 8);
    GEN_ASSERT(p1 != nullptr, "Allocation failed");
    GEN_ASSERT(IsAligned(p1, 8), "Alignment failed");

    void* p2 = alloc.Allocate(128, 16);
    GEN_ASSERT(p2 != nullptr, "Allocation failed");
    GEN_ASSERT(IsAligned(p2, 16), "Alignment failed");

    GEN_ASSERT(alloc.GetAllocationCount() == 2, "Allocation count mismatch");

    alloc.Reset();
    GEN_ASSERT(alloc.GetAllocatedBytes() == 0, "Should be empty after reset");
    GEN_ASSERT(alloc.GetAllocationCount() == 0, "Count should be 0 after reset");

    std::printf("  [LinearAllocator] PASSED\n");
}

static void TestStackAllocator()
{
    constexpr usize kCapacity = 1024;
    alignas(16) u8 buffer[kCapacity];

    StackAllocator alloc(buffer, kCapacity);

    void* p1 = alloc.Allocate(32, 8);
    GEN_ASSERT(p1 != nullptr, "Allocation failed");

    StackMarker marker = alloc.GetMarker();

    void* p2 = alloc.Allocate(64, 16);
    GEN_ASSERT(p2 != nullptr, "Allocation failed");

    void* p3 = alloc.Allocate(128, 8);
    GEN_ASSERT(p3 != nullptr, "Allocation failed");

    usize bytesBeforeFree = alloc.GetAllocatedBytes();
    alloc.FreeToMarker(marker);
    GEN_ASSERT(alloc.GetAllocatedBytes() < bytesBeforeFree, "FreeToMarker should reduce used bytes");

    // Test StackScope RAII
    {
        StackScope scope(alloc);
        void* scoped = alloc.Allocate(256, 8);
        GEN_ASSERT(scoped != nullptr, "Scoped allocation failed");
    }
    // After scope, should be back to marker position
    GEN_ASSERT(alloc.GetAllocatedBytes() == marker.offset, "StackScope should restore marker");

    std::printf("  [StackAllocator] PASSED\n");
}

static void TestPoolAllocator()
{
    constexpr usize kBlockSize = 64;
    constexpr usize kBlockCount = 16;
    constexpr usize kCapacity = kBlockSize * kBlockCount;
    alignas(64) u8 buffer[kCapacity];

    PoolAllocator alloc(buffer, kCapacity, kBlockSize, alignof(void*));
    GEN_ASSERT(alloc.GetTotalBlockCount() >= kBlockCount, "Block count mismatch");
    GEN_ASSERT(alloc.GetFreeBlockCount() == alloc.GetTotalBlockCount(), "Should start all free");

    void* blocks[kBlockCount];
    for (usize i = 0; i < kBlockCount; ++i)
    {
        blocks[i] = alloc.Allocate(kBlockSize);
        GEN_ASSERT(blocks[i] != nullptr, "Pool allocation failed");
    }
    GEN_ASSERT(alloc.GetFreeBlockCount() == 0, "Should be exhausted");

    // Free half the blocks
    for (usize i = 0; i < kBlockCount / 2; ++i)
    {
        alloc.Deallocate(blocks[i]);
    }
    GEN_ASSERT(alloc.GetFreeBlockCount() == kBlockCount / 2, "Free count mismatch");

    // Re-allocate
    for (usize i = 0; i < kBlockCount / 2; ++i)
    {
        void* p = alloc.Allocate(kBlockSize);
        GEN_ASSERT(p != nullptr, "Re-allocation failed");
    }

    alloc.Reset();
    GEN_ASSERT(alloc.GetFreeBlockCount() == alloc.GetTotalBlockCount(), "Should be all free after reset");

    std::printf("  [PoolAllocator] PASSED\n");
}

static void TestFrameAllocator()
{
    constexpr usize kCapacity = 4096;
    alignas(16) u8 bufferA[kCapacity];
    alignas(16) u8 bufferB[kCapacity];

    FrameAllocator alloc(bufferA, bufferB, kCapacity);
    GEN_ASSERT(alloc.GetCurrentBufferIndex() == 0, "Should start at buffer 0");

    void* p1 = alloc.Allocate(256, 16);
    GEN_ASSERT(p1 != nullptr, "Frame 0 allocation failed");
    GEN_ASSERT(alloc.GetAllocatedBytes() > 0, "Should have bytes allocated");

    alloc.Swap();
    GEN_ASSERT(alloc.GetCurrentBufferIndex() == 1, "Should be at buffer 1 after swap");
    GEN_ASSERT(alloc.GetAllocatedBytes() == 0, "New buffer should be empty");

    void* p2 = alloc.Allocate(128, 8);
    GEN_ASSERT(p2 != nullptr, "Frame 1 allocation failed");

    alloc.Swap();
    GEN_ASSERT(alloc.GetCurrentBufferIndex() == 0, "Should be back at buffer 0");
    GEN_ASSERT(alloc.GetAllocatedBytes() == 0, "Buffer 0 should be reset");

    std::printf("  [FrameAllocator] PASSED\n");
}

static void TestSystemAllocator()
{
    SystemAllocator alloc;

    void* p1 = alloc.Allocate(256, 16);
    GEN_ASSERT(p1 != nullptr, "System allocation failed");
    GEN_ASSERT(IsAligned(p1, 16), "System allocation alignment failed");
    GEN_ASSERT(alloc.GetAllocationCount() == 1, "Allocation count mismatch");

    void* p2 = alloc.Allocate(1024, 64);
    GEN_ASSERT(p2 != nullptr, "System allocation failed");
    GEN_ASSERT(alloc.GetAllocationCount() == 2, "Allocation count mismatch");

    alloc.Deallocate(p1);
    GEN_ASSERT(alloc.GetAllocationCount() == 1, "Count should decrease after dealloc");

    alloc.Deallocate(p2);
    GEN_ASSERT(alloc.GetAllocationCount() == 0, "Should have no active allocations");

    std::printf("  [SystemAllocator] PASSED\n");
}

// ── Phase 2 Tests: Containers & Utilities ───────────────────────────────────

static void TestSpan()
{
    i32 data[] = {10, 20, 30, 40, 50};
    Span<i32> span(data, 5);

    GEN_ASSERT(span.Size() == 5, "Span size mismatch");
    GEN_ASSERT(!span.IsEmpty(), "Span should not be empty");
    GEN_ASSERT(span[0] == 10, "Span element mismatch");
    GEN_ASSERT(span[4] == 50, "Span element mismatch");
    GEN_ASSERT(span.Front() == 10, "Span front mismatch");
    GEN_ASSERT(span.Back() == 50, "Span back mismatch");

    Span<i32> first3 = span.First(3);
    GEN_ASSERT(first3.Size() == 3, "First subspan size");
    GEN_ASSERT(first3[2] == 30, "First subspan element");

    Span<i32> last2 = span.Last(2);
    GEN_ASSERT(last2.Size() == 2, "Last subspan size");
    GEN_ASSERT(last2[0] == 40, "Last subspan element");

    Span<i32> sub = span.Subspan(1, 3);
    GEN_ASSERT(sub.Size() == 3, "Subspan size");
    GEN_ASSERT(sub[0] == 20, "Subspan element");

    // Range-based for
    i32 sum = 0;
    for (i32 val : span) { sum += val; }
    GEN_ASSERT(sum == 150, "Span iteration sum");

    // Empty span
    Span<i32> empty;
    GEN_ASSERT(empty.IsEmpty(), "Empty span should be empty");
    GEN_ASSERT(empty.Size() == 0, "Empty span size");

    // C-array construction
    Span<i32> fromArr(data);
    GEN_ASSERT(fromArr.Size() == 5, "C-array span size");

    std::printf("  [Span] PASSED\n");
}

static void TestFixedArray()
{
    FixedArray<i32, 8> arr;
    GEN_ASSERT(arr.IsEmpty(), "Should start empty");
    GEN_ASSERT(arr.Capacity() == 8, "Capacity should be 8");

    arr.PushBack(10);
    arr.PushBack(20);
    arr.PushBack(30);
    GEN_ASSERT(arr.Size() == 3, "Size mismatch");
    GEN_ASSERT(arr[0] == 10, "Element mismatch");
    GEN_ASSERT(arr[1] == 20, "Element mismatch");
    GEN_ASSERT(arr[2] == 30, "Element mismatch");
    GEN_ASSERT(arr.Front() == 10, "Front mismatch");
    GEN_ASSERT(arr.Back() == 30, "Back mismatch");

    arr.PopBack();
    GEN_ASSERT(arr.Size() == 2, "Size after pop");
    GEN_ASSERT(arr.Back() == 20, "Back after pop");

    arr.PushBack(40);
    arr.PushBack(50);
    arr.RemoveSwapBack(0); // Remove 10, swap 50 into position 0
    GEN_ASSERT(arr.Size() == 3, "Size after RemoveSwapBack");
    GEN_ASSERT(arr[0] == 50, "Swapped element");

    arr.Clear();
    GEN_ASSERT(arr.IsEmpty(), "Should be empty after Clear");

    // EmplaceBack
    arr.EmplaceBack(99);
    GEN_ASSERT(arr[0] == 99, "EmplaceBack value");

    // Fill to capacity
    arr.Clear();
    for (i32 i = 0; i < 8; ++i) { arr.PushBack(i); }
    GEN_ASSERT(arr.IsFull(), "Should be full at capacity");

    // Range-based for
    i32 sum = 0;
    for (i32 val : arr) { sum += val; }
    GEN_ASSERT(sum == 28, "FixedArray iteration sum"); // 0+1+...+7 = 28

    std::printf("  [FixedArray] PASSED\n");
}

static void TestArray()
{
    SystemAllocator sysAlloc;

    // Empty array
    Array<i32> arr(&sysAlloc);
    GEN_ASSERT(arr.IsEmpty(), "Should start empty");
    GEN_ASSERT(arr.Size() == 0, "Size should be 0");

    // PushBack
    for (i32 i = 0; i < 100; ++i)
    {
        arr.PushBack(i * 10);
    }
    GEN_ASSERT(arr.Size() == 100, "Size should be 100");
    GEN_ASSERT(arr[0] == 0, "First element");
    GEN_ASSERT(arr[99] == 990, "Last element");
    GEN_ASSERT(arr.Front() == 0, "Front");
    GEN_ASSERT(arr.Back() == 990, "Back");

    // PopBack
    arr.PopBack();
    GEN_ASSERT(arr.Size() == 99, "Size after PopBack");
    GEN_ASSERT(arr.Back() == 980, "Back after PopBack");

    // RemoveSwapBack
    arr.RemoveSwapBack(0); // Remove 0, swap 980 into position 0
    GEN_ASSERT(arr.Size() == 98, "Size after RemoveSwapBack");
    GEN_ASSERT(arr[0] == 980, "Swapped element");

    // Clear
    arr.Clear();
    GEN_ASSERT(arr.IsEmpty(), "Should be empty after Clear");

    // Construct with count + value
    Array<i32> filled(&sysAlloc, static_cast<usize>(5), 42);
    GEN_ASSERT(filled.Size() == 5, "Filled size");
    for (usize i = 0; i < 5; ++i)
    {
        GEN_ASSERT(filled[i] == 42, "Filled value");
    }

    // Construct from Span
    i32 data[] = {1, 2, 3, 4};
    Array<i32> fromSpan(&sysAlloc, Span<const i32>(data, 4));
    GEN_ASSERT(fromSpan.Size() == 4, "FromSpan size");
    GEN_ASSERT(fromSpan[2] == 3, "FromSpan element");

    // ToSpan
    Span<i32> span = fromSpan.ToSpan();
    GEN_ASSERT(span.Size() == 4, "ToSpan size");

    // Resize
    fromSpan.Resize(6);
    GEN_ASSERT(fromSpan.Size() == 6, "Resize grow");
    fromSpan.Resize(2);
    GEN_ASSERT(fromSpan.Size() == 2, "Resize shrink");

    // Insert
    Array<i32> ins(&sysAlloc);
    ins.PushBack(1);
    ins.PushBack(3);
    ins.Insert(1, 2); // Insert 2 at index 1
    GEN_ASSERT(ins.Size() == 3, "Insert size");
    GEN_ASSERT(ins[0] == 1, "Insert [0]");
    GEN_ASSERT(ins[1] == 2, "Insert [1]");
    GEN_ASSERT(ins[2] == 3, "Insert [2]");

    // RemoveAt (ordered)
    ins.RemoveAt(1);
    GEN_ASSERT(ins.Size() == 2, "RemoveAt size");
    GEN_ASSERT(ins[0] == 1, "RemoveAt [0]");
    GEN_ASSERT(ins[1] == 3, "RemoveAt [1]");

    // Move semantics
    Array<i32> moved(static_cast<Array<i32>&&>(ins));
    GEN_ASSERT(moved.Size() == 2, "Move size");
    GEN_ASSERT(ins.IsEmpty(), "Moved-from should be empty");

    // Clone
    Array<i32> cloned = moved.Clone(&sysAlloc);
    GEN_ASSERT(cloned.Size() == 2, "Clone size");
    GEN_ASSERT(cloned[0] == 1, "Clone element");

    // Range-based for
    i32 sum = 0;
    for (i32 val : cloned) { sum += val; }
    GEN_ASSERT(sum == 4, "Array iteration sum");

    std::printf("  [Array] PASSED\n");
}

static void TestHashMap()
{
    SystemAllocator sysAlloc;

    HashMap<u32, i32> map(&sysAlloc);
    GEN_ASSERT(map.IsEmpty(), "Should start empty");
    GEN_ASSERT(map.Size() == 0, "Size should be 0");

    // Insert
    map.Insert(1, 100);
    map.Insert(2, 200);
    map.Insert(3, 300);
    GEN_ASSERT(map.Size() == 3, "Size after insert");

    // Contains
    GEN_ASSERT(map.Contains(1), "Should contain key 1");
    GEN_ASSERT(map.Contains(2), "Should contain key 2");
    GEN_ASSERT(map.Contains(3), "Should contain key 3");
    GEN_ASSERT(!map.Contains(4), "Should not contain key 4");

    // Find
    i32* v1 = map.Find(1);
    GEN_ASSERT(v1 != nullptr, "Find key 1");
    GEN_ASSERT(*v1 == 100, "Value for key 1");

    i32* v4 = map.Find(4);
    GEN_ASSERT(v4 == nullptr, "Find key 4 should be null");

    // Update existing key
    map.Insert(2, 222);
    i32* v2 = map.Find(2);
    GEN_ASSERT(*v2 == 222, "Updated value for key 2");

    // TryInsert (should not overwrite)
    map.TryInsert(2, 999);
    GEN_ASSERT(*map.Find(2) == 222, "TryInsert should not overwrite");

    // Remove
    GEN_ASSERT(map.Remove(2), "Remove key 2 should succeed");
    GEN_ASSERT(!map.Contains(2), "Key 2 removed");
    GEN_ASSERT(map.Size() == 2, "Size after remove");

    GEN_ASSERT(!map.Remove(99), "Remove non-existent should fail");

    // Many entries (test rehash)
    HashMap<u32, u32> bigMap(&sysAlloc);
    for (u32 i = 0; i < 1000; ++i)
    {
        bigMap.Insert(i, i * i);
    }
    GEN_ASSERT(bigMap.Size() == 1000, "Big map size");
    for (u32 i = 0; i < 1000; ++i)
    {
        u32* val = bigMap.Find(i);
        GEN_ASSERT(val != nullptr, "Big map find");
        GEN_ASSERT(*val == i * i, "Big map value");
    }

    // Remove half
    for (u32 i = 0; i < 500; ++i)
    {
        GEN_ASSERT(bigMap.Remove(i), "Big map remove");
    }
    GEN_ASSERT(bigMap.Size() == 500, "Big map size after removes");

    // Verify remaining
    for (u32 i = 500; i < 1000; ++i)
    {
        GEN_ASSERT(bigMap.Contains(i), "Big map remaining key");
    }

    // ForEach
    usize count = 0;
    bigMap.ForEach([&count](const u32& /*key*/, const u32& /*value*/) { ++count; });
    GEN_ASSERT(count == 500, "ForEach count");

    // Clear
    bigMap.Clear();
    GEN_ASSERT(bigMap.IsEmpty(), "Should be empty after Clear");

    // Iterator
    HashMap<u32, i32> iterMap(&sysAlloc);
    iterMap.Insert(10, 1);
    iterMap.Insert(20, 2);
    iterMap.Insert(30, 3);

    i32 iterSum = 0;
    for (auto entry : iterMap)
    {
        iterSum += entry.value;
    }
    GEN_ASSERT(iterSum == 6, "Iterator sum");

    std::printf("  [HashMap] PASSED\n");
}

static void TestSparseSet()
{
    SystemAllocator sysAlloc;

    SparseSet<f32> set(&sysAlloc);
    GEN_ASSERT(set.IsEmpty(), "Should start empty");

    // Add
    set.Add(5, 1.0f);
    set.Add(10, 2.0f);
    set.Add(3, 3.0f);
    GEN_ASSERT(set.Size() == 3, "Size after add");

    // Contains
    GEN_ASSERT(set.Contains(5), "Contains 5");
    GEN_ASSERT(set.Contains(10), "Contains 10");
    GEN_ASSERT(set.Contains(3), "Contains 3");
    GEN_ASSERT(!set.Contains(0), "Should not contain 0");
    GEN_ASSERT(!set.Contains(100), "Should not contain 100");

    // Get
    GEN_ASSERT(set.Get(5) == 1.0f, "Get 5");
    GEN_ASSERT(set.Get(10) == 2.0f, "Get 10");
    GEN_ASSERT(set.Get(3) == 3.0f, "Get 3");

    // TryGet
    f32* val = set.TryGet(5);
    GEN_ASSERT(val != nullptr && *val == 1.0f, "TryGet 5");
    GEN_ASSERT(set.TryGet(999) == nullptr, "TryGet non-existent");

    // Remove (swap-back)
    set.Remove(10);
    GEN_ASSERT(set.Size() == 2, "Size after remove");
    GEN_ASSERT(!set.Contains(10), "10 removed");
    GEN_ASSERT(set.Contains(5), "5 still present");
    GEN_ASSERT(set.Contains(3), "3 still present");

    // Add more entries (test growth)
    for (u32 i = 100; i < 200; ++i)
    {
        set.Add(i, static_cast<f32>(i));
    }
    GEN_ASSERT(set.Size() == 102, "Size after batch add");

    for (u32 i = 100; i < 200; ++i)
    {
        GEN_ASSERT(set.Contains(i), "Batch contains");
        GEN_ASSERT(set.Get(i) == static_cast<f32>(i), "Batch get");
    }

    // Clear
    set.Clear();
    GEN_ASSERT(set.IsEmpty(), "Empty after clear");

    std::printf("  [SparseSet] PASSED\n");
}

static void TestRingBuffer()
{
    SystemAllocator sysAlloc;

    RingBuffer<i32> ring(&sysAlloc, 4);
    GEN_ASSERT(ring.IsEmpty(), "Should start empty");
    GEN_ASSERT(ring.Capacity() == 4, "Capacity");

    ring.PushBack(1);
    ring.PushBack(2);
    ring.PushBack(3);
    GEN_ASSERT(ring.Size() == 3, "Size after push");
    GEN_ASSERT(ring.Front() == 1, "Front");
    GEN_ASSERT(ring.Back() == 3, "Back");

    ring.PopFront();
    GEN_ASSERT(ring.Size() == 2, "Size after pop");
    GEN_ASSERT(ring.Front() == 2, "Front after pop");

    ring.PushBack(4);
    ring.PushBack(5);
    GEN_ASSERT(ring.IsFull(), "Should be full");
    GEN_ASSERT(!ring.TryPushBack(6), "TryPushBack should fail when full");

    // Index access
    GEN_ASSERT(ring[0] == 2, "Index 0");
    GEN_ASSERT(ring[1] == 3, "Index 1");
    GEN_ASSERT(ring[2] == 4, "Index 2");
    GEN_ASSERT(ring[3] == 5, "Index 3");

    // Wrap-around test: pop all, then push again
    ring.Clear();
    GEN_ASSERT(ring.IsEmpty(), "Empty after clear");

    for (i32 i = 0; i < 20; ++i)
    {
        ring.PushBack(i);
        if (ring.Size() > 2)
        {
            ring.PopFront();
        }
    }
    GEN_ASSERT(ring.Size() == 2, "Size after wrap-around");

    std::printf("  [RingBuffer] PASSED\n");
}

static void TestStringView()
{
    StringView sv("Hello, Genesis!");
    GEN_ASSERT(sv.Length() == 15, "Length");
    GEN_ASSERT(!sv.IsEmpty(), "Not empty");
    GEN_ASSERT(sv[0] == 'H', "First char");
    GEN_ASSERT(sv.Front() == 'H', "Front");
    GEN_ASSERT(sv.Back() == '!', "Back");

    // Substr
    StringView sub = sv.Substr(7, 7);
    GEN_ASSERT(sub.Length() == 7, "Substr length");
    GEN_ASSERT(sub == StringView("Genesis"), "Substr content");

    // Prefix / Suffix
    GEN_ASSERT(sv.Prefix(5) == StringView("Hello"), "Prefix");
    GEN_ASSERT(sv.Suffix(8) == StringView("Genesis!"), "Suffix");

    // Find
    GEN_ASSERT(sv.Find('G') == 7, "Find char");
    GEN_ASSERT(sv.Find('Z') == StringView::kNpos, "Find missing char");
    GEN_ASSERT(sv.Find(StringView("Genesis")) == 7, "Find substr");

    // Contains
    GEN_ASSERT(sv.Contains('!'), "Contains char");
    GEN_ASSERT(sv.Contains(StringView("Hello")), "Contains substr");
    GEN_ASSERT(!sv.Contains(StringView("xyz")), "Not contains");

    // StartsWith / EndsWith
    GEN_ASSERT(sv.StartsWith(StringView("Hello")), "StartsWith");
    GEN_ASSERT(sv.EndsWith(StringView("sis!")), "EndsWith");

    // Comparison
    StringView a("abc");
    StringView b("abc");
    StringView c("xyz");
    GEN_ASSERT(a == b, "Equality");
    GEN_ASSERT(a != c, "Inequality");

    // Empty view
    StringView empty;
    GEN_ASSERT(empty.IsEmpty(), "Empty has length 0");

    std::printf("  [StringView] PASSED\n");
}

static void TestStringId()
{
    // Basic construction
    constexpr StringId id1("player");
    constexpr StringId id2("player");
    constexpr StringId id3("enemy");

    GEN_ASSERT(id1 == id2, "Same string should produce same hash");
    GEN_ASSERT(id1 != id3, "Different strings should differ");
    GEN_ASSERT(id1.IsValid(), "Should be valid");

    // Default construction
    constexpr StringId empty;
    GEN_ASSERT(!empty.IsValid(), "Default should be invalid");

    // FromHash
    constexpr StringId fromHash = StringId::FromHash(12345);
    GEN_ASSERT(fromHash.GetHash() == 12345, "FromHash value");

    // From StringView
    StringView sv("player");
    StringId fromView(sv);
    GEN_ASSERT(fromView == id1, "StringView should hash same as const char*");

    // User-defined literal
    using namespace Genesis;
    constexpr StringId literal = "player"_sid;
    GEN_ASSERT(literal == id1, "Literal should match");

    // Compile-time hash
    static_assert(StringId("test").GetHash() != 0, "Compile-time hash should be non-zero");
    static_assert(StringId("a") != StringId("b"), "Different strings at compile time");

    std::printf("  [StringId] PASSED\n");
}

static void TestString()
{
    SystemAllocator sysAlloc;

    // Empty string
    String empty(&sysAlloc);
    GEN_ASSERT(empty.IsEmpty(), "Should start empty");
    GEN_ASSERT(empty.Length() == 0, "Length 0");

    // From C string
    String hello(&sysAlloc, "Hello");
    GEN_ASSERT(hello.Length() == 5, "Length");
    GEN_ASSERT(!hello.IsEmpty(), "Not empty");
    GEN_ASSERT(hello[0] == 'H', "First char");
    GEN_ASSERT(hello.Front() == 'H', "Front");
    GEN_ASSERT(hello.Back() == 'o', "Back");

    // CStr is null-terminated
    GEN_ASSERT(hello.CStr()[5] == '\0', "Null terminator");

    // Append
    hello.Append(", World!");
    GEN_ASSERT(hello.Length() == 13, "Length after Append");
    GEN_ASSERT(hello == StringView("Hello, World!"), "Content after Append");

    // PushBack
    hello.PushBack('!');
    GEN_ASSERT(hello.Back() == '!', "PushBack char");

    // Clear
    hello.Clear();
    GEN_ASSERT(hello.IsEmpty(), "Empty after Clear");

    // operator+=
    String cat(&sysAlloc, "foo");
    cat += StringView("bar");
    cat += '!';
    GEN_ASSERT(cat == StringView("foobar!"), "operator+=");

    // ToView
    StringView view = cat.ToView();
    GEN_ASSERT(view.Length() == 7, "ToView length");

    // Implicit conversion to StringView
    StringView implicitView = cat;
    GEN_ASSERT(implicitView == StringView("foobar!"), "Implicit conversion");

    // Resize
    cat.Resize(3, ' ');
    GEN_ASSERT(cat.Length() == 3, "Resize shrink");
    GEN_ASSERT(cat == StringView("foo"), "Content after resize");
    cat.Resize(6, 'x');
    GEN_ASSERT(cat.Length() == 6, "Resize grow");
    GEN_ASSERT(cat == StringView("fooxxx"), "Content after resize grow");

    // Move semantics
    String moved(static_cast<String&&>(cat));
    GEN_ASSERT(moved.Length() == 6, "Moved string length");
    GEN_ASSERT(cat.IsEmpty(), "Moved-from should be empty");

    // Clone
    String cloned = moved.Clone(&sysAlloc);
    GEN_ASSERT(cloned == StringView("fooxxx"), "Clone content");
    GEN_ASSERT(cloned.Length() == moved.Length(), "Clone length");

    // Range-based for
    String abc(&sysAlloc, "abc");
    usize charCount = 0;
    for (char ch : abc) { (void)ch; ++charCount; }
    GEN_ASSERT(charCount == 3, "Range-for count");

    // Reserve
    String reserved(&sysAlloc);
    reserved.Reserve(256);
    GEN_ASSERT(reserved.Capacity() >= 256, "Reserve capacity");

    std::printf("  [String] PASSED\n");
}

// ── Phase 3 Tests: Logging & Math ───────────────────────────────────────────

using LogSeverity = Genesis::Core::Log::Severity;
using LogCategory = Genesis::Core::Log::Category;

static void TestLogging()
{
    // Test severity and category string conversion
    GEN_ASSERT(
        std::strcmp(Genesis::Core::Log::SeverityToString(LogSeverity::Info), "INFO") == 0,
        "SeverityToString(Info)");
    GEN_ASSERT(
        std::strcmp(Genesis::Core::Log::CategoryToString(LogCategory::Core), "Core") == 0,
        "CategoryToString(Core)");

    // Test severity filtering
    Genesis::Core::Log::SetMinSeverity(LogSeverity::Trace);
    GEN_ASSERT(Genesis::Core::Log::GetMinSeverity() == LogSeverity::Trace, "GetMinSeverity");

    // Test category enable/disable
    Genesis::Core::Log::SetCategoryEnabled(LogCategory::Core, true);
    GEN_ASSERT(Genesis::Core::Log::IsCategoryEnabled(LogCategory::Core), "Category should be enabled");

    Genesis::Core::Log::SetCategoryEnabled(LogCategory::Core, false);
    GEN_ASSERT(!Genesis::Core::Log::IsCategoryEnabled(LogCategory::Core), "Category should be disabled");

    // Re-enable for subsequent use
    Genesis::Core::Log::SetCategoryEnabled(LogCategory::Core, true);

    // Test actual log output (visual verification — messages appear on stderr)
    GEN_LOG_INFO(LogCategory::Core, "Log system test: integer=%d, float=%.2f", 42, 3.14f);
    GEN_LOG_WARN(LogCategory::Renderer, "Warning test: %s", "all clear");
    GEN_LOG_ERROR(LogCategory::Physics, "Error test: code=%d", 404);

    // Test severity filtering (set to Warn, Trace/Debug/Info should be suppressed)
    Genesis::Core::Log::SetMinSeverity(LogSeverity::Warn);
    GEN_LOG_INFO(LogCategory::Core, "THIS SHOULD BE SUPPRESSED (severity filter)");
    GEN_LOG_WARN(LogCategory::Core, "This warning SHOULD appear (at threshold)");

    // Reset back to Trace for other tests
    Genesis::Core::Log::SetMinSeverity(LogSeverity::Trace);

    std::printf("  [Log] PASSED\n");
}

static void TestMathCommonExtended()
{
    // Constants
    GEN_ASSERT(ApproxEqual(kPi, 3.14159265f), "Pi constant");
    GEN_ASSERT(ApproxEqual(kTwoPi, kPi * 2.0f), "TwoPi constant");
    GEN_ASSERT(ApproxEqual(kHalfPi, kPi * 0.5f), "HalfPi constant");

    // DegToRad / RadToDeg
    GEN_ASSERT(ApproxEqual(DegToRad(180.0f), kPi), "DegToRad(180)");
    GEN_ASSERT(ApproxEqual(DegToRad(90.0f), kHalfPi), "DegToRad(90)");
    GEN_ASSERT(ApproxEqual(RadToDeg(kPi), 180.0f), "RadToDeg(Pi)");

    // Abs
    GEN_ASSERT(Abs(-5) == 5, "Abs(-5)");
    GEN_ASSERT(Abs(3.0f) == 3.0f, "Abs(3.0)");

    // Sign
    GEN_ASSERT(Sign(5) == 1, "Sign(5)");
    GEN_ASSERT(Sign(-3) == -1, "Sign(-3)");
    GEN_ASSERT(Sign(0) == 0, "Sign(0)");

    // Sqrt / InvSqrt
    GEN_ASSERT(ApproxEqual(Sqrt(4.0f), 2.0f), "Sqrt(4)");
    GEN_ASSERT(ApproxEqual(Sqrt(9.0f), 3.0f), "Sqrt(9)");
    GEN_ASSERT(ApproxEqual(InvSqrt(4.0f), 0.5f), "InvSqrt(4)");

    // Trig
    GEN_ASSERT(ApproxEqual(Sin(0.0f), 0.0f), "Sin(0)");
    GEN_ASSERT(ApproxEqual(Cos(0.0f), 1.0f), "Cos(0)");
    GEN_ASSERT(ApproxEqual(Sin(kHalfPi), 1.0f), "Sin(Pi/2)");

    // ApproxEqual / ApproxZero
    GEN_ASSERT(ApproxEqual(1.0f, 1.0f + 1e-7f), "ApproxEqual close");
    GEN_ASSERT(!ApproxEqual(1.0f, 2.0f), "ApproxEqual far");
    GEN_ASSERT(ApproxZero(1e-8f), "ApproxZero small");
    GEN_ASSERT(!ApproxZero(1.0f), "ApproxZero large");

    // SmoothStep
    GEN_ASSERT(ApproxEqual(SmoothStep(0.0f), 0.0f), "SmoothStep(0)");
    GEN_ASSERT(ApproxEqual(SmoothStep(1.0f), 1.0f), "SmoothStep(1)");
    GEN_ASSERT(ApproxEqual(SmoothStep(0.5f), 0.5f), "SmoothStep(0.5)");

    // InverseLerp / Remap
    GEN_ASSERT(ApproxEqual(InverseLerp(0.0f, 10.0f, 5.0f), 0.5f), "InverseLerp");
    GEN_ASSERT(ApproxEqual(Remap(5.0f, 0.0f, 10.0f, 0.0f, 100.0f), 50.0f), "Remap");

    std::printf("  [MathCommon Extended] PASSED\n");
}

static void TestVec2()
{
    // Construction
    Vec2 a;
    GEN_ASSERT(a.x == 0.0f && a.y == 0.0f, "Vec2 default");

    Vec2 b(3.0f, 4.0f);
    GEN_ASSERT(b.x == 3.0f && b.y == 4.0f, "Vec2(3,4)");

    Vec2 c(5.0f);
    GEN_ASSERT(c.x == 5.0f && c.y == 5.0f, "Vec2(5)");

    // Static factories
    GEN_ASSERT(Vec2::Zero() == Vec2(0.0f, 0.0f), "Vec2::Zero");
    GEN_ASSERT(Vec2::One() == Vec2(1.0f, 1.0f), "Vec2::One");
    GEN_ASSERT(Vec2::UnitX() == Vec2(1.0f, 0.0f), "Vec2::UnitX");
    GEN_ASSERT(Vec2::UnitY() == Vec2(0.0f, 1.0f), "Vec2::UnitY");

    // Arithmetic
    Vec2 d = b + Vec2(1.0f, 2.0f);
    GEN_ASSERT(d == Vec2(4.0f, 6.0f), "Vec2 add");

    Vec2 e = b - Vec2(1.0f, 1.0f);
    GEN_ASSERT(e == Vec2(2.0f, 3.0f), "Vec2 sub");

    Vec2 f = b * 2.0f;
    GEN_ASSERT(f == Vec2(6.0f, 8.0f), "Vec2 scale");

    Vec2 g = b / 2.0f;
    GEN_ASSERT(g.ApproxEqual(Vec2(1.5f, 2.0f)), "Vec2 div");

    Vec2 h = -b;
    GEN_ASSERT(h == Vec2(-3.0f, -4.0f), "Vec2 negate");

    // Dot product
    GEN_ASSERT(ApproxEqual(b.Dot(Vec2(1.0f, 0.0f)), 3.0f), "Vec2 dot");

    // 2D cross
    GEN_ASSERT(ApproxEqual(Vec2(1.0f, 0.0f).Cross(Vec2(0.0f, 1.0f)), 1.0f), "Vec2 cross");

    // Length
    GEN_ASSERT(ApproxEqual(b.LengthSquared(), 25.0f), "Vec2 lengthSq");
    GEN_ASSERT(ApproxEqual(b.Length(), 5.0f), "Vec2 length");

    // Normalize
    Vec2 norm = b.Normalized();
    GEN_ASSERT(ApproxEqual(norm.Length(), 1.0f), "Vec2 normalized length");
    GEN_ASSERT(norm.ApproxEqual(Vec2(0.6f, 0.8f)), "Vec2 normalized values");

    // Distance
    GEN_ASSERT(ApproxEqual(Vec2(0.0f, 0.0f).Distance(Vec2(3.0f, 4.0f)), 5.0f), "Vec2 distance");

    // Perpendicular
    Vec2 perp = Vec2(1.0f, 0.0f).Perpendicular();
    GEN_ASSERT(perp.ApproxEqual(Vec2(0.0f, 1.0f)), "Vec2 perpendicular");

    // Lerp
    Vec2 lerped = Vec2::Lerp(Vec2::Zero(), Vec2::One(), 0.5f);
    GEN_ASSERT(lerped.ApproxEqual(Vec2(0.5f, 0.5f)), "Vec2 lerp");

    // Component access
    GEN_ASSERT(b[0] == 3.0f && b[1] == 4.0f, "Vec2 index access");

    // Scalar * Vec2
    Vec2 scalarMul = 3.0f * Vec2(1.0f, 2.0f);
    GEN_ASSERT(scalarMul == Vec2(3.0f, 6.0f), "scalar * Vec2");

    std::printf("  [Vec2] PASSED\n");
}

static void TestVec3()
{
    // Construction
    Vec3 a;
    GEN_ASSERT(a.x == 0.0f && a.y == 0.0f && a.z == 0.0f, "Vec3 default");

    Vec3 b(1.0f, 2.0f, 3.0f);
    GEN_ASSERT(b.x == 1.0f && b.y == 2.0f && b.z == 3.0f, "Vec3(1,2,3)");

    Vec3 c(5.0f);
    GEN_ASSERT(c.x == 5.0f && c.y == 5.0f && c.z == 5.0f, "Vec3(5)");

    // From Vec2
    Vec3 fromVec2(Vec2(1.0f, 2.0f), 3.0f);
    GEN_ASSERT(fromVec2 == Vec3(1.0f, 2.0f, 3.0f), "Vec3 from Vec2");

    // Static factories
    GEN_ASSERT(Vec3::Zero() == Vec3(0.0f, 0.0f, 0.0f), "Vec3::Zero");
    GEN_ASSERT(Vec3::One() == Vec3(1.0f, 1.0f, 1.0f), "Vec3::One");
    GEN_ASSERT(Vec3::Up() == Vec3(0.0f, 1.0f, 0.0f), "Vec3::Up");
    GEN_ASSERT(Vec3::Right() == Vec3(1.0f, 0.0f, 0.0f), "Vec3::Right");
    GEN_ASSERT(Vec3::Forward() == Vec3(0.0f, 0.0f, -1.0f), "Vec3::Forward (right-handed)");

    // Arithmetic
    GEN_ASSERT((b + Vec3(1.0f, 1.0f, 1.0f)) == Vec3(2.0f, 3.0f, 4.0f), "Vec3 add");
    GEN_ASSERT((b - Vec3(1.0f, 1.0f, 1.0f)) == Vec3(0.0f, 1.0f, 2.0f), "Vec3 sub");
    GEN_ASSERT((b * 2.0f) == Vec3(2.0f, 4.0f, 6.0f), "Vec3 scale");
    GEN_ASSERT((-b) == Vec3(-1.0f, -2.0f, -3.0f), "Vec3 negate");

    // Component-wise multiply
    GEN_ASSERT((Vec3(2.0f, 3.0f, 4.0f) * Vec3(3.0f, 2.0f, 1.0f)) == Vec3(6.0f, 6.0f, 4.0f), "Vec3 comp mul");

    // Dot product
    GEN_ASSERT(ApproxEqual(b.Dot(Vec3(1.0f, 0.0f, 0.0f)), 1.0f), "Vec3 dot X");
    GEN_ASSERT(ApproxEqual(b.Dot(Vec3(1.0f, 1.0f, 1.0f)), 6.0f), "Vec3 dot 111");

    // Cross product
    Vec3 cross = Vec3::Right().Cross(Vec3::Up());
    GEN_ASSERT(cross.ApproxEqual(Vec3(0.0f, 0.0f, 1.0f)), "Vec3 cross R×U = +Z");

    Vec3 cross2 = Vec3(1.0f, 0.0f, 0.0f).Cross(Vec3(0.0f, 0.0f, 1.0f));
    GEN_ASSERT(cross2.ApproxEqual(Vec3(0.0f, -1.0f, 0.0f)), "Vec3 cross X×Z");

    // Length
    Vec3 v345(3.0f, 4.0f, 0.0f);
    GEN_ASSERT(ApproxEqual(v345.LengthSquared(), 25.0f), "Vec3 lengthSq");
    GEN_ASSERT(ApproxEqual(v345.Length(), 5.0f), "Vec3 length");

    // Normalize
    Vec3 norm = v345.Normalized();
    GEN_ASSERT(ApproxEqual(norm.Length(), 1.0f), "Vec3 normalized length");

    // NormalizedSafe
    Vec3 safe = Vec3::Zero().NormalizedSafe();
    GEN_ASSERT(safe == Vec3::Zero(), "Vec3 NormalizedSafe(zero)");

    // Distance
    GEN_ASSERT(ApproxEqual(Vec3::Zero().Distance(Vec3(3.0f, 4.0f, 0.0f)), 5.0f), "Vec3 distance");

    // Project
    Vec3 projected = Vec3(3.0f, 4.0f, 0.0f).Project(Vec3::Right());
    GEN_ASSERT(projected.ApproxEqual(Vec3(3.0f, 0.0f, 0.0f)), "Vec3 project");

    // Reject
    Vec3 rejected = Vec3(3.0f, 4.0f, 0.0f).Reject(Vec3::Right());
    GEN_ASSERT(rejected.ApproxEqual(Vec3(0.0f, 4.0f, 0.0f)), "Vec3 reject");

    // Reflect
    Vec3 reflected = Vec3(1.0f, -1.0f, 0.0f).Reflect(Vec3::Up());
    GEN_ASSERT(reflected.ApproxEqual(Vec3(1.0f, 1.0f, 0.0f)), "Vec3 reflect");

    // Lerp
    Vec3 lerped = Vec3::Lerp(Vec3::Zero(), Vec3::One(), 0.5f);
    GEN_ASSERT(lerped.ApproxEqual(Vec3(0.5f, 0.5f, 0.5f)), "Vec3 lerp");

    // Min / Max / Clamp
    Vec3 minV = Vec3::Min(Vec3(1.0f, 5.0f, 3.0f), Vec3(4.0f, 2.0f, 6.0f));
    GEN_ASSERT(minV == Vec3(1.0f, 2.0f, 3.0f), "Vec3::Min");

    Vec3 maxV = Vec3::Max(Vec3(1.0f, 5.0f, 3.0f), Vec3(4.0f, 2.0f, 6.0f));
    GEN_ASSERT(maxV == Vec3(4.0f, 5.0f, 6.0f), "Vec3::Max");

    // Free functions
    GEN_ASSERT(ApproxEqual(Dot(b, Vec3(1.0f, 1.0f, 1.0f)), 6.0f), "Free Dot");
    GEN_ASSERT(Cross(Vec3::Right(), Vec3::Up()).ApproxEqual(Vec3(0.0f, 0.0f, 1.0f)), "Free Cross");

    // Index access
    GEN_ASSERT(b[0] == 1.0f && b[1] == 2.0f && b[2] == 3.0f, "Vec3 index");

    std::printf("  [Vec3] PASSED\n");
}

static void TestVec4()
{
    // Construction
    Vec4 a;
    GEN_ASSERT(a.x == 0.0f && a.y == 0.0f && a.z == 0.0f && a.w == 0.0f, "Vec4 default");

    Vec4 b(1.0f, 2.0f, 3.0f, 4.0f);
    GEN_ASSERT(b.x == 1.0f && b.y == 2.0f && b.z == 3.0f && b.w == 4.0f, "Vec4(1,2,3,4)");

    // From Vec3
    Vec4 fromVec3(Vec3(1.0f, 2.0f, 3.0f), 1.0f);
    GEN_ASSERT(fromVec3 == Vec4(1.0f, 2.0f, 3.0f, 1.0f), "Vec4 from Vec3");

    // From Vec2
    Vec4 fromVec2(Vec2(1.0f, 2.0f), 3.0f, 4.0f);
    GEN_ASSERT(fromVec2 == Vec4(1.0f, 2.0f, 3.0f, 4.0f), "Vec4 from Vec2");

    // Static factories
    GEN_ASSERT(Vec4::Zero() == Vec4(0.0f, 0.0f, 0.0f, 0.0f), "Vec4::Zero");
    GEN_ASSERT(Vec4::One() == Vec4(1.0f, 1.0f, 1.0f, 1.0f), "Vec4::One");

    // Arithmetic
    GEN_ASSERT((b + Vec4(1.0f, 1.0f, 1.0f, 1.0f)) == Vec4(2.0f, 3.0f, 4.0f, 5.0f), "Vec4 add");
    GEN_ASSERT((b * 2.0f) == Vec4(2.0f, 4.0f, 6.0f, 8.0f), "Vec4 scale");
    GEN_ASSERT((-b) == Vec4(-1.0f, -2.0f, -3.0f, -4.0f), "Vec4 negate");

    // Dot
    GEN_ASSERT(ApproxEqual(b.Dot(Vec4(1.0f, 0.0f, 0.0f, 0.0f)), 1.0f), "Vec4 dot");
    GEN_ASSERT(ApproxEqual(b.Dot(Vec4(1.0f, 1.0f, 1.0f, 1.0f)), 10.0f), "Vec4 dot sum");

    // Length
    Vec4 v(1.0f, 0.0f, 0.0f, 0.0f);
    GEN_ASSERT(ApproxEqual(v.Length(), 1.0f), "Vec4 unit length");

    Vec4 v2(3.0f, 4.0f, 0.0f, 0.0f);
    GEN_ASSERT(ApproxEqual(v2.Length(), 5.0f), "Vec4 length 3-4");

    // Normalize
    Vec4 norm = b.Normalized();
    GEN_ASSERT(ApproxEqual(norm.Length(), 1.0f), "Vec4 normalized length");

    // Truncation
    GEN_ASSERT(b.XYZ() == Vec3(1.0f, 2.0f, 3.0f), "Vec4::XYZ");
    GEN_ASSERT(b.XY() == Vec2(1.0f, 2.0f), "Vec4::XY");

    // Lerp
    Vec4 lerped = Vec4::Lerp(Vec4::Zero(), Vec4::One(), 0.5f);
    GEN_ASSERT(lerped.ApproxEqual(Vec4(0.5f, 0.5f, 0.5f, 0.5f)), "Vec4 lerp");

    std::printf("  [Vec4] PASSED\n");
}

static void TestMat4x4()
{
    // Default is identity
    Mat4x4 identity;
    GEN_ASSERT(identity(0, 0) == 1.0f, "Identity [0,0]");
    GEN_ASSERT(identity(1, 1) == 1.0f, "Identity [1,1]");
    GEN_ASSERT(identity(2, 2) == 1.0f, "Identity [2,2]");
    GEN_ASSERT(identity(3, 3) == 1.0f, "Identity [3,3]");
    GEN_ASSERT(identity(0, 1) == 0.0f, "Identity off-diagonal");

    GEN_ASSERT(identity == Mat4x4::Identity(), "Mat4x4::Identity()");

    // Identity * vector = same vector
    Vec4 v(1.0f, 2.0f, 3.0f, 1.0f);
    Vec4 result = identity * v;
    GEN_ASSERT(result.ApproxEqual(v), "Identity * vec4");

    // Identity * Identity = Identity
    Mat4x4 id2 = identity * identity;
    GEN_ASSERT(id2.ApproxEqual(identity), "Identity * Identity");

    // Translation
    Mat4x4 trans = Mat4x4::Translation(Vec3(5.0f, 10.0f, 15.0f));
    Vec3 translated = trans.TransformPoint(Vec3::Zero());
    GEN_ASSERT(translated.ApproxEqual(Vec3(5.0f, 10.0f, 15.0f)), "Translation transform point");

    // TransformDirection ignores translation
    Vec3 dir = trans.TransformDirection(Vec3::Right());
    GEN_ASSERT(dir.ApproxEqual(Vec3::Right()), "Translation does not affect direction");

    // Scale
    Mat4x4 scale = Mat4x4::Scale(Vec3(2.0f, 3.0f, 4.0f));
    Vec3 scaled = scale.TransformPoint(Vec3(1.0f, 1.0f, 1.0f));
    GEN_ASSERT(scaled.ApproxEqual(Vec3(2.0f, 3.0f, 4.0f)), "Scale transform point");

    // Rotation around Z axis (90 degrees: X becomes Y, Y becomes -X)
    Mat4x4 rotZ = Mat4x4::RotationZ(kHalfPi);
    Vec3 rotated = rotZ.TransformDirection(Vec3::Right());
    GEN_ASSERT(rotated.ApproxEqual(Vec3(0.0f, 1.0f, 0.0f), kLargeEpsilon), "RotZ 90° transforms Right to Up");

    // Rotation X
    Mat4x4 rotX = Mat4x4::RotationX(kHalfPi);
    Vec3 rotatedY = rotX.TransformDirection(Vec3::Up());
    GEN_ASSERT(rotatedY.ApproxEqual(Vec3(0.0f, 0.0f, 1.0f), kLargeEpsilon), "RotX 90° transforms Up to +Z");

    // Rotation Y
    Mat4x4 rotY = Mat4x4::RotationY(kHalfPi);
    Vec3 rotatedX = rotY.TransformDirection(Vec3::Right());
    GEN_ASSERT(rotatedX.ApproxEqual(Vec3(0.0f, 0.0f, -1.0f), kLargeEpsilon), "RotY 90° transforms Right to -Z");

    // Transpose
    Mat4x4 m(
        1.0f, 5.0f,  9.0f, 13.0f,
        2.0f, 6.0f, 10.0f, 14.0f,
        3.0f, 7.0f, 11.0f, 15.0f,
        4.0f, 8.0f, 12.0f, 16.0f);
    Mat4x4 mt = m.Transposed();
    GEN_ASSERT(ApproxEqual(mt(0, 1), m(1, 0)), "Transpose check");
    GEN_ASSERT(ApproxEqual(mt(2, 3), m(3, 2)), "Transpose check 2");

    // Double transpose = original
    Mat4x4 mtt = mt.Transposed();
    GEN_ASSERT(mtt.ApproxEqual(m), "Double transpose = original");

    // Determinant of identity = 1
    GEN_ASSERT(ApproxEqual(identity.Determinant(), 1.0f), "Det(Identity) = 1");

    // Inverse of identity = identity
    Mat4x4 invId = identity.Inverse();
    GEN_ASSERT(invId.ApproxEqual(identity), "Inv(Identity) = Identity");

    // Inverse of translation
    Mat4x4 invTrans = trans.Inverse();
    Mat4x4 shouldBeId = trans * invTrans;
    GEN_ASSERT(shouldBeId.ApproxEqual(identity, kLargeEpsilon), "T * T^-1 = I");

    // Inverse of scale
    Mat4x4 invScale = scale.Inverse();
    Mat4x4 shouldBeId2 = scale * invScale;
    GEN_ASSERT(shouldBeId2.ApproxEqual(identity, kLargeEpsilon), "S * S^-1 = I");

    // Inverse of rotation
    Mat4x4 invRotZ = rotZ.Inverse();
    Mat4x4 shouldBeId3 = rotZ * invRotZ;
    GEN_ASSERT(shouldBeId3.ApproxEqual(identity, kLargeEpsilon), "R * R^-1 = I");

    // GetTranslation
    GEN_ASSERT(trans.GetTranslation().ApproxEqual(Vec3(5.0f, 10.0f, 15.0f)), "GetTranslation");

    // GetScale
    Vec3 extractedScale = scale.GetScale();
    GEN_ASSERT(extractedScale.ApproxEqual(Vec3(2.0f, 3.0f, 4.0f)), "GetScale");

    // LookAt (basic test — camera at (0,0,5) looking at origin)
    Mat4x4 view = Mat4x4::LookAt(Vec3(0.0f, 0.0f, 5.0f), Vec3::Zero(), Vec3::Up());
    Vec3 viewOrigin = view.TransformPoint(Vec3(0.0f, 0.0f, 5.0f));
    GEN_ASSERT(viewOrigin.ApproxEqual(Vec3::Zero(), kLargeEpsilon), "LookAt transforms eye to origin");

    // Perspective (basic — just ensure it doesn't crash and has valid structure)
    Mat4x4 proj = Mat4x4::Perspective(DegToRad(60.0f), 16.0f / 9.0f, 0.1f, 1000.0f);
    GEN_ASSERT(!ApproxZero(proj.Determinant()), "Perspective has non-zero determinant");
    GEN_ASSERT(ApproxEqual(proj(3, 2), -1.0f), "Perspective [3,2] = -1 (right-handed)");

    // Ortho (basic validity test)
    Mat4x4 ortho = Mat4x4::Ortho(-10.0f, 10.0f, -10.0f, 10.0f, 0.1f, 100.0f);
    GEN_ASSERT(!ApproxZero(ortho.Determinant()), "Ortho has non-zero determinant");

    std::printf("  [Mat4x4] PASSED\n");
}

static void TestQuat()
{
    // Default is identity
    Quat identity;
    GEN_ASSERT(identity.x == 0.0f && identity.y == 0.0f && identity.z == 0.0f && identity.w == 1.0f,
        "Quat default is identity");
    GEN_ASSERT(identity == Quat::Identity(), "Quat::Identity()");

    // Identity rotation doesn't change vectors
    Vec3 v = identity.RotateVector(Vec3::Right());
    GEN_ASSERT(v.ApproxEqual(Vec3::Right()), "Identity rotation is no-op");

    // Length of identity = 1
    GEN_ASSERT(ApproxEqual(identity.Length(), 1.0f), "Identity length = 1");
    GEN_ASSERT(ApproxEqual(identity.LengthSquared(), 1.0f), "Identity lengthSq = 1");

    // FromAxisAngle: 90° around Y
    Quat rotY90 = Quat::FromAxisAngle(Vec3::Up(), kHalfPi);
    Vec3 rotatedRight = rotY90.RotateVector(Vec3::Right());
    GEN_ASSERT(rotatedRight.ApproxEqual(Vec3(0.0f, 0.0f, -1.0f), kLargeEpsilon),
        "90° Y rotation: Right → -Z");

    Vec3 rotatedFwd = rotY90.RotateVector(Vec3::Forward());
    GEN_ASSERT(rotatedFwd.ApproxEqual(Vec3(-1.0f, 0.0f, 0.0f), kLargeEpsilon),
        "90° Y rotation: Forward → -X");

    // FromAxisAngle: 90° around X
    Quat rotX90 = Quat::FromAxisAngle(Vec3::Right(), kHalfPi);
    Vec3 rotatedUp = rotX90.RotateVector(Vec3::Up());
    GEN_ASSERT(rotatedUp.ApproxEqual(Vec3(0.0f, 0.0f, 1.0f), kLargeEpsilon),
        "90° X rotation: Up → +Z");

    // Quaternion multiplication (compose rotations)
    Quat combined = rotY90 * rotX90;
    GEN_ASSERT(ApproxEqual(combined.Length(), 1.0f, kLargeEpsilon), "Combined quat is unit");

    // Conjugate of unit quaternion = inverse
    Quat conj = identity.Conjugate();
    GEN_ASSERT(conj == Quat(0.0f, 0.0f, 0.0f, 1.0f), "Identity conjugate");

    Quat inv = rotY90.Inverse();
    Quat shouldBeId = rotY90 * inv;
    GEN_ASSERT(shouldBeId.ApproxEqual(Quat::Identity(), kLargeEpsilon), "q * q^-1 = identity");

    // Normalize
    Quat unnorm(1.0f, 2.0f, 3.0f, 4.0f);
    Quat normed = unnorm.Normalized();
    GEN_ASSERT(ApproxEqual(normed.Length(), 1.0f), "Normalized length = 1");

    // ToMat4x4: compare rotation results
    Mat4x4 mat = rotY90.ToMat4x4();
    Vec3 matRotated = mat.TransformDirection(Vec3::Right());
    GEN_ASSERT(matRotated.ApproxEqual(rotatedRight, kLargeEpsilon), "Quat.ToMat4 matches RotateVector");

    // GetAxis / GetAngle
    Vec3 axis = rotY90.GetAxis();
    GEN_ASSERT(axis.ApproxEqual(Vec3::Up(), kLargeEpsilon), "GetAxis of Y rotation");
    f32 angle = rotY90.GetAngle();
    GEN_ASSERT(ApproxEqual(angle, kHalfPi, kLargeEpsilon), "GetAngle of 90° rotation");

    // ToEuler round-trip
    Quat fromEuler = Quat::FromEuler(0.0f, kHalfPi, 0.0f); // 90° yaw only
    f32 pitch, yaw, roll;
    fromEuler.ToEuler(pitch, yaw, roll);
    GEN_ASSERT(ApproxEqual(yaw, kHalfPi, kLargeEpsilon), "Euler round-trip yaw");

    // Slerp
    Quat slerped = Quat::Slerp(Quat::Identity(), rotY90, 0.0f);
    GEN_ASSERT(slerped.ApproxEqual(Quat::Identity(), kLargeEpsilon), "Slerp t=0");

    Quat slerped1 = Quat::Slerp(Quat::Identity(), rotY90, 1.0f);
    GEN_ASSERT(slerped1.ApproxEqual(rotY90, kLargeEpsilon), "Slerp t=1");

    // Nlerp
    Quat nlerped = Quat::Nlerp(Quat::Identity(), rotY90, 0.5f);
    GEN_ASSERT(ApproxEqual(nlerped.Length(), 1.0f, kLargeEpsilon), "Nlerp is unit");

    // Direction helpers
    Vec3 fwd = rotY90.GetForward();
    Vec3 right = rotY90.GetRight();
    Vec3 up = rotY90.GetUp();
    GEN_ASSERT(up.ApproxEqual(Vec3::Up(), kLargeEpsilon), "Y rotation preserves Up");
    (void)fwd;
    (void)right;

    // ApproxEqual handles double-cover (q == -q)
    GEN_ASSERT(rotY90.ApproxEqual(-rotY90), "Double-cover: q ≈ -q");

    std::printf("  [Quat] PASSED\n");
}

static void TestGeometricPrimitives()
{
    // ── Ray ─────────────────────────────────────────────────────────────────
    Ray ray(Vec3(0.0f, 0.0f, 0.0f), Vec3(0.0f, 0.0f, -1.0f));
    GEN_ASSERT(ray.PointAt(0.0f).ApproxEqual(Vec3::Zero()), "Ray at t=0");
    GEN_ASSERT(ray.PointAt(5.0f).ApproxEqual(Vec3(0.0f, 0.0f, -5.0f)), "Ray at t=5");

    // ── Plane ───────────────────────────────────────────────────────────────
    Plane ground(Vec3::Up(), 0.0f); // XZ plane at y=0
    GEN_ASSERT(ApproxEqual(ground.DistanceTo(Vec3(0.0f, 5.0f, 0.0f)), 5.0f), "Plane dist above");
    GEN_ASSERT(ApproxEqual(ground.DistanceTo(Vec3(0.0f, -3.0f, 0.0f)), -3.0f), "Plane dist below");
    GEN_ASSERT(ground.IsInFront(Vec3(0.0f, 1.0f, 0.0f)), "Plane in front");
    GEN_ASSERT(ground.IsBehind(Vec3(0.0f, -1.0f, 0.0f)), "Plane behind");
    GEN_ASSERT(ground.IsOnPlane(Vec3(5.0f, 0.0f, 3.0f)), "Plane on plane");

    Vec3 closest = ground.ClosestPoint(Vec3(3.0f, 7.0f, 2.0f));
    GEN_ASSERT(closest.ApproxEqual(Vec3(3.0f, 0.0f, 2.0f)), "Plane closest point");

    // Plane from normal + point
    Plane atHeight(Vec3::Up(), Vec3(0.0f, 10.0f, 0.0f));
    GEN_ASSERT(atHeight.IsOnPlane(Vec3(5.0f, 10.0f, 3.0f)), "Plane from point");

    // Plane from three points
    Plane fromPts = PlaneFromPoints(
        Vec3(0.0f, 0.0f, 0.0f),
        Vec3(0.0f, 0.0f, 1.0f),
        Vec3(1.0f, 0.0f, 0.0f));
    GEN_ASSERT(fromPts.normal.ApproxEqual(Vec3::Up(), kLargeEpsilon), "Plane from 3 points normal");

    // ── AABB ────────────────────────────────────────────────────────────────
    AABB box(Vec3(-1.0f, -1.0f, -1.0f), Vec3(1.0f, 1.0f, 1.0f));
    GEN_ASSERT(box.IsValid(), "AABB is valid");
    GEN_ASSERT(box.Center().ApproxEqual(Vec3::Zero()), "AABB center");
    GEN_ASSERT(box.Extents().ApproxEqual(Vec3::One()), "AABB extents");
    GEN_ASSERT(box.Size().ApproxEqual(Vec3(2.0f, 2.0f, 2.0f)), "AABB size");

    // Containment
    GEN_ASSERT(box.Contains(Vec3::Zero()), "AABB contains center");
    GEN_ASSERT(box.Contains(Vec3(0.5f, 0.5f, 0.5f)), "AABB contains inside");
    GEN_ASSERT(!box.Contains(Vec3(2.0f, 0.0f, 0.0f)), "AABB not contains outside");

    // AABB contains AABB
    AABB inner(Vec3(-0.5f, -0.5f, -0.5f), Vec3(0.5f, 0.5f, 0.5f));
    GEN_ASSERT(box.Contains(inner), "AABB contains AABB");
    GEN_ASSERT(!inner.Contains(box), "Small AABB doesn't contain large");

    // Intersection
    AABB box2(Vec3(0.0f, 0.0f, 0.0f), Vec3(2.0f, 2.0f, 2.0f));
    GEN_ASSERT(box.Intersects(box2), "Overlapping AABBs intersect");

    AABB box3(Vec3(5.0f, 5.0f, 5.0f), Vec3(6.0f, 6.0f, 6.0f));
    GEN_ASSERT(!box.Intersects(box3), "Non-overlapping AABBs don't intersect");

    // Expand
    AABB grown;
    grown.Expand(Vec3(1.0f, 2.0f, 3.0f));
    grown.Expand(Vec3(-1.0f, -2.0f, -3.0f));
    GEN_ASSERT(grown.IsValid(), "Expanded AABB is valid");
    GEN_ASSERT(grown.min == Vec3(-1.0f, -2.0f, -3.0f), "Expanded AABB min");
    GEN_ASSERT(grown.max == Vec3(1.0f, 2.0f, 3.0f), "Expanded AABB max");

    // FromCenterExtents
    AABB fromCenter = AABB::FromCenterExtents(Vec3(5.0f, 5.0f, 5.0f), Vec3(1.0f, 1.0f, 1.0f));
    GEN_ASSERT(fromCenter.min == Vec3(4.0f, 4.0f, 4.0f), "FromCenterExtents min");
    GEN_ASSERT(fromCenter.max == Vec3(6.0f, 6.0f, 6.0f), "FromCenterExtents max");

    // Closest point
    Vec3 cp = box.ClosestPoint(Vec3(5.0f, 0.0f, 0.0f));
    GEN_ASSERT(cp.ApproxEqual(Vec3(1.0f, 0.0f, 0.0f)), "AABB closest point");

    // Ray-AABB intersection
    Vec3 rayDir(0.0f, 0.0f, -1.0f);
    Vec3 rayDirInv(kF32Max, kF32Max, -1.0f); // 1/0 → large, 1/-1 → -1
    f32 tMin, tMax;
    bool hit = box.IntersectsRay(Vec3(0.0f, 0.0f, 5.0f), Vec3(kInfinity, kInfinity, -1.0f), tMin, tMax);
    GEN_ASSERT(hit, "Ray hits AABB");

    // Default AABB is invalid
    AABB empty;
    GEN_ASSERT(!empty.IsValid(), "Default AABB is invalid");

    std::printf("  [Geometric Primitives] PASSED\n");
}

static void TestFrustum()
{
    // Create a simple view-projection matrix
    Mat4x4 view = Mat4x4::LookAt(Vec3(0.0f, 0.0f, 5.0f), Vec3::Zero(), Vec3::Up());
    Mat4x4 proj = Mat4x4::Perspective(DegToRad(90.0f), 1.0f, 0.1f, 100.0f);
    Mat4x4 vp = proj * view;

    Frustum frustum(vp);

    // Origin should be inside the frustum (camera looks at it from z=5)
    GEN_ASSERT(frustum.ContainsPoint(Vec3::Zero()), "Origin inside frustum");

    // Point far behind camera should be outside
    GEN_ASSERT(!frustum.ContainsPoint(Vec3(0.0f, 0.0f, 200.0f)), "Far behind outside frustum");

    // AABB at origin should be inside
    AABB smallBox(Vec3(-0.5f, -0.5f, -0.5f), Vec3(0.5f, 0.5f, 0.5f));
    FrustumResult result = frustum.TestAABB(smallBox);
    GEN_ASSERT(result != FrustumResult::Outside, "Small AABB at origin not outside");

    // AABB far away should be outside
    AABB farBox(Vec3(1000.0f, 1000.0f, 1000.0f), Vec3(1001.0f, 1001.0f, 1001.0f));
    FrustumResult farResult = frustum.TestAABB(farBox);
    GEN_ASSERT(farResult == FrustumResult::Outside, "Far AABB outside frustum");

    // Sphere test — origin sphere
    FrustumResult sphereResult = frustum.TestSphere(Vec3::Zero(), 1.0f);
    GEN_ASSERT(sphereResult != FrustumResult::Outside, "Origin sphere not outside");

    std::printf("  [Frustum] PASSED\n");
}

static void TestTRSMatrix()
{
    // Test TRS composition: translate + rotate + scale
    Vec3 translation(5.0f, 0.0f, 0.0f);
    Quat rotation = Quat::FromAxisAngle(Vec3::Up(), kHalfPi);
    Vec3 scale(2.0f, 2.0f, 2.0f);

    Mat4x4 trs = Mat4x4::TRS(translation, rotation, scale);

    // Check that translation is preserved
    GEN_ASSERT(trs.GetTranslation().ApproxEqual(translation, kLargeEpsilon), "TRS translation");

    // Transform a point: scale first, then rotate, then translate
    Vec3 point(1.0f, 0.0f, 0.0f);
    Vec3 transformed = trs.TransformPoint(point);

    // Expected: scale (1,0,0)*2 = (2,0,0), rotate 90° Y = (0,0,-2), translate = (5,0,-2)
    GEN_ASSERT(transformed.ApproxEqual(Vec3(5.0f, 0.0f, -2.0f), kLargeEpsilon), "TRS transform point");

    std::printf("  [TRS Matrix] PASSED\n");
}

// ── Phase 4: Platform Abstraction Tests ─────────────────────────────────────

static void TestTimer()
{
    using namespace Genesis::Platform;

    Timer timer;
    timer.Initialize();

    GEN_ASSERT(timer.Frequency() > 0, "Timer frequency must be positive");
    GEN_ASSERT(timer.FrameCount() == 0, "Frame count starts at 0");
    GEN_ASSERT(timer.DeltaTime() == 0.0, "Delta time starts at 0");
    GEN_ASSERT(timer.TotalTime() == 0.0, "Total time starts at 0");

    // Tick a few times
    Genesis::Platform::ThreadSleep(10); // Sleep ~10ms to get measurable delta
    timer.Tick();

    GEN_ASSERT(timer.FrameCount() == 1, "Frame count after first tick");
    GEN_ASSERT(timer.DeltaTime() > 0.0, "Delta time after tick must be positive");
    GEN_ASSERT(timer.DeltaTime() < 1.0, "Delta time should be less than 1 second");
    GEN_ASSERT(timer.TotalTime() > 0.0, "Total time after tick must be positive");

    f32 fps = timer.FramesPerSecond();
    GEN_ASSERT(fps > 0.0f, "FPS must be positive after tick");

    // Tick again
    timer.Tick();
    GEN_ASSERT(timer.FrameCount() == 2, "Frame count after second tick");

    // Reset
    timer.Reset();
    GEN_ASSERT(timer.FrameCount() == 0, "Frame count after reset");

    std::printf("  [Timer] PASSED (freq=%lld Hz)\n", timer.Frequency());
}

static void TestThreading()
{
    using namespace Genesis::Platform;

    // Test hardware thread count
    u32 hwThreads = GetHardwareThreadCount();
    GEN_ASSERT(hwThreads > 0, "Must have at least 1 hardware thread");
    std::printf("  [Threading] Hardware threads: %u\n", hwThreads);

    // Test current thread ID
    u64 mainThreadId = GetCurrentThreadId();
    GEN_ASSERT(mainThreadId != 0, "Main thread ID should be non-zero");

    // Test AtomicCounter
    AtomicCounter counter(0);
    GEN_ASSERT(counter.Load() == 0, "Counter starts at 0");
    (void)counter.Increment();
    GEN_ASSERT(counter.Load() == 1, "Counter after increment");
    (void)counter.Decrement();
    GEN_ASSERT(counter.Load() == 0, "Counter after decrement");
    counter.Store(42);
    GEN_ASSERT(counter.Load() == 42, "Counter after store");

    Genesis::i32 expected = 42;
    bool exchanged = counter.CompareExchange(expected, 100);
    GEN_ASSERT(exchanged, "CompareExchange should succeed");
    GEN_ASSERT(counter.Load() == 100, "Counter after CAS");

    // Test Mutex and ScopedLock
    Mutex mutex;
    {
        ScopedLock lock(mutex);
        // Just verify it doesn't deadlock or crash
    }

    // Test Thread creation
    AtomicCounter threadResult(0);
    Thread worker;
    worker.Start("TestWorker", [](void* data)
    {
        auto* result = static_cast<AtomicCounter*>(data);
        result->Store(42);
    }, &threadResult);

    worker.Join();
    GEN_ASSERT(threadResult.Load() == 42, "Worker thread should have set value to 42");

    // Test ConditionVariable
    Mutex cvMutex;
    ConditionVariable cv;
    AtomicCounter cvResult(0);

    struct CVData
    {
        Mutex* mutex;
        ConditionVariable* cv;
        AtomicCounter* result;
    };

    CVData cvData{ &cvMutex, &cv, &cvResult };

    Thread cvWorker;
    cvWorker.Start("CVWorker", [](void* data)
    {
        auto* d = static_cast<CVData*>(data);
        // Signal that we're done
        d->result->Store(1);
        d->cv->NotifyOne();
    }, &cvData);

    // Wait for the worker to signal
    cvMutex.Lock();
    cv.Wait(cvMutex, [&cvResult]() { return cvResult.Load() == 1; });
    cvMutex.Unlock();

    GEN_ASSERT(cvResult.Load() == 1, "CV worker should have signaled");
    cvWorker.Join();

    std::printf("  [Threading] PASSED\n");
}

static void TestFileSystem()
{
    using namespace Genesis::Platform;
    using namespace Genesis::Core::Memory;

    // Need an allocator for file reading
    constexpr Genesis::usize kBufSize = 4096;
    alignas(16) Genesis::u8 buffer[kBufSize];
    LinearAllocator alloc(buffer, kBufSize);

    // Test FileExists on a file that should exist (the executable itself or CMakeLists)
    // We test with our known project structure
    bool exists = FileExists("CMakeLists.txt");
    std::printf("  [FileSystem] CMakeLists.txt exists: %s\n", exists ? "yes" : "no");
    // Note: existence depends on working directory, so we don't assert

    // Test IsDirectory
    bool isDir = IsDirectory(".");
    GEN_ASSERT(isDir, "Current directory should be a directory");

    // Test write and read round-trip
    const char* testContent = "Genesis Engine FileSystem test!";
    Genesis::usize contentLen = 0;
    for (const char* p = testContent; *p; ++p) { ++contentLen; }

    auto writeResult = WriteFileText("_genesis_test_tmp.txt",
        Genesis::StringView(testContent, contentLen));
    GEN_ASSERT(writeResult.IsOk(), "WriteFileText should succeed");

    // Verify it exists
    GEN_ASSERT(FileExists("_genesis_test_tmp.txt"), "Written file should exist");

    // Read it back
    alloc.Reset();
    auto readResult = ReadFileText("_genesis_test_tmp.txt", &alloc);
    GEN_ASSERT(readResult.IsOk(), "ReadFileText should succeed");

    auto& readData = readResult.Value();
    // Compare contents (readData includes null terminator)
    bool contentMatch = true;
    for (Genesis::usize i = 0; i < contentLen; ++i)
    {
        if (readData[i] != testContent[i])
        {
            contentMatch = false;
            break;
        }
    }
    GEN_ASSERT(contentMatch, "File content round-trip should match");

    // Get file size
    auto sizeResult = GetFileSize("_genesis_test_tmp.txt");
    GEN_ASSERT(sizeResult.IsOk(), "GetFileSize should succeed");
    GEN_ASSERT(sizeResult.Value() == contentLen, "File size should match content length");

    // Clean up test file
    std::remove("_genesis_test_tmp.txt");

    std::printf("  [FileSystem] PASSED\n");
}

static void TestWindowAndInput()
{
    using namespace Genesis::Platform;

    // Create and immediately destroy a window to validate GLFW integration
    Window window;
    WindowDesc desc{
        .width = 800,
        .height = 600,
        .title = "Genesis - Phase 4 Test",
        .fullscreen = false,
        .resizable = true,
        .centered = true,
    };

    bool initOk = window.Initialize(desc);
    GEN_ASSERT(initOk, "Window should initialize successfully");

    GEN_ASSERT(window.Width() == 800, "Window width should be 800");
    GEN_ASSERT(window.Height() == 600, "Window height should be 600");
    GEN_ASSERT(window.FramebufferWidth() > 0, "Framebuffer width should be positive");
    GEN_ASSERT(window.FramebufferHeight() > 0, "Framebuffer height should be positive");
    GEN_ASSERT(!window.ShouldClose(), "Window should not want to close yet");
    GEN_ASSERT(window.GetGLFWWindow() != nullptr, "GLFW window should be valid");

    // Test Input system
    Input input;
    input.Initialize(window.GetGLFWWindow());

    // Poll and update once
    window.PollEvents();
    input.Update();

    // No keys should be pressed (no user interaction)
    GEN_ASSERT(!input.IsKeyDown(Key::Escape), "Escape should not be down");
    GEN_ASSERT(input.IsKeyUp(Key::Escape), "Escape should be up");
    GEN_ASSERT(!input.IsKeyPressed(Key::Escape), "Escape should not be pressed");
    GEN_ASSERT(!input.IsMouseButtonDown(MouseButton::Left), "LMB should not be down");

    // Mouse position should be valid (0,0 or window coordinates)
    // Just ensure no crash
    f64 mx = input.MouseX();
    f64 my = input.MouseY();
    std::printf("  [Input] Mouse pos: (%.1f, %.1f)\n", mx, my);

    // Clean up
    input.Shutdown();
    window.Shutdown();

    std::printf("  [Window & Input] PASSED\n");
}

static void TestPlatformFacade()
{
    namespace GP = Genesis::Platform;

    GP::Platform platform;
    GP::PlatformDesc desc{
        .window = {
            .width = 1280,
            .height = 720,
            .title = "Genesis - Platform Test",
            .fullscreen = false,
            .resizable = true,
            .centered = true,
        },
    };

    bool initOk = platform.Initialize(desc);
    GEN_ASSERT(initOk, "Platform should initialize successfully");
    GEN_ASSERT(platform.IsInitialized(), "Platform should report initialized");

    // Run a few frames
    constexpr u32 kTestFrames = 10;
    for (u32 i = 0; i < kTestFrames; ++i)
    {
        platform.BeginFrame();

        if (platform.GetWindow().ShouldClose())
        {
            break;
        }
    }

    // Verify timer ticked
    GEN_ASSERT(platform.GetTimer().FrameCount() == kTestFrames,
        "Timer should have ticked the correct number of frames");
    GEN_ASSERT(platform.GetTimer().TotalTime() > 0.0,
        "Total time should be positive after frames");

    // Verify window is still valid
    GEN_ASSERT(platform.GetWindow().Width() == 1280, "Window width");
    GEN_ASSERT(platform.GetWindow().Height() == 720, "Window height");

    // Capture timing before shutdown
    f64 totalTime = platform.GetTimer().TotalTime();

    platform.Shutdown();
    GEN_ASSERT(!platform.IsInitialized(), "Platform should report not initialized after shutdown");

    std::printf("  [Platform Facade] PASSED (%u frames, %.3f ms total)\n",
        kTestFrames, totalTime * 1000.0);
}

// ── Phase 10: ECS Core Tests ────────────────────────────────────────────────

// Test component types (POD structs, as required by ECS rules)
struct Position
{
    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 z = 0.0f;
};

struct Velocity
{
    f32 dx = 0.0f;
    f32 dy = 0.0f;
    f32 dz = 0.0f;
};

struct Health
{
    i32 current = 100;
    i32 max     = 100;
};

// Tag component (zero-size archetype differentiator)
struct IsStatic {};

static void TestEntity()
{
    using namespace Genesis::ECS;

    // Default entity is invalid
    Entity e;
    GEN_ASSERT(!e.IsValid(), "Default entity should be invalid");
    GEN_ASSERT(e == Entity::Invalid(), "Default entity should equal Invalid()");

    // Constructed entity
    Entity a{0, 0};
    Entity b{0, 0};
    Entity c{1, 0};
    Entity d{0, 1};

    GEN_ASSERT(a == b, "Same index+gen should be equal");
    GEN_ASSERT(a != c, "Different index should not be equal");
    GEN_ASSERT(a != d, "Different generation should not be equal");
    GEN_ASSERT(a.IsValid(), "Entity with index 0 should be valid");

    // Size check
    GEN_ASSERT(sizeof(Entity) == 8, "Entity must be 8 bytes");

    std::printf("  [Entity] PASSED\n");
}

static void TestComponentInfo()
{
    using namespace Genesis::ECS;

    // TypeIds are unique per type
    TypeId posId = GetTypeId<Position>();
    TypeId velId = GetTypeId<Velocity>();
    TypeId healthId = GetTypeId<Health>();

    GEN_ASSERT(posId != velId, "Position and Velocity should have different TypeIds");
    GEN_ASSERT(posId != healthId, "Position and Health should have different TypeIds");
    GEN_ASSERT(velId != healthId, "Velocity and Health should have different TypeIds");

    // Same type always returns same TypeId
    GEN_ASSERT(GetTypeId<Position>() == posId, "TypeId should be stable");

    // ComponentInfo populated correctly
    const ComponentInfo& posInfo = GetComponentInfo<Position>();
    GEN_ASSERT(posInfo.typeId == posId, "ComponentInfo typeId mismatch");
    GEN_ASSERT(posInfo.size == sizeof(Position), "ComponentInfo size mismatch");
    GEN_ASSERT(posInfo.alignment == alignof(Position), "ComponentInfo alignment mismatch");
    GEN_ASSERT(posInfo.construct != nullptr, "ComponentInfo construct should not be null");
    GEN_ASSERT(posInfo.destruct != nullptr, "ComponentInfo destruct should not be null");
    GEN_ASSERT(posInfo.isTrivial, "Position should be trivial");

    // FindComponentInfo works after GetComponentInfo is called
    const ComponentInfo* found = FindComponentInfo(posId);
    GEN_ASSERT(found != nullptr, "FindComponentInfo should find Position");
    GEN_ASSERT(found->typeId == posId, "FindComponentInfo typeId mismatch");

    std::printf("  [ComponentInfo] PASSED\n");
}

static void TestArchetype()
{
    using namespace Genesis::ECS;

    // Setup allocator
    SystemAllocator sysAlloc;

    // Register component infos
    const ComponentInfo& posInfo = GetComponentInfo<Position>();
    const ComponentInfo& velInfo = GetComponentInfo<Velocity>();

    const ComponentInfo* infos[] = {&posInfo, &velInfo};

    // Create archetype with Position + Velocity
    Archetype archetype(&sysAlloc, infos, 2, 0);

    GEN_ASSERT(archetype.GetColumnCount() == 2, "Should have 2 columns");
    GEN_ASSERT(archetype.GetEntityCount() == 0, "Should start empty");
    GEN_ASSERT(archetype.HasComponent(GetTypeId<Position>()), "Should have Position");
    GEN_ASSERT(archetype.HasComponent(GetTypeId<Velocity>()), "Should have Velocity");
    GEN_ASSERT(!archetype.HasComponent(GetTypeId<Health>()), "Should not have Health");

    // Allocate entities
    Entity e0{0, 0};
    Entity e1{1, 0};
    Entity e2{2, 0};

    auto loc0 = archetype.AllocateEntity(e0);
    auto loc1 = archetype.AllocateEntity(e1);
    auto loc2 = archetype.AllocateEntity(e2);

    GEN_ASSERT(archetype.GetEntityCount() == 3, "Should have 3 entities");

    // Set component data
    u32 posCol = archetype.GetColumnIndex(GetTypeId<Position>());
    u32 velCol = archetype.GetColumnIndex(GetTypeId<Velocity>());
    GEN_ASSERT(posCol != kInvalidIndex, "Position column should exist");
    GEN_ASSERT(velCol != kInvalidIndex, "Velocity column should exist");

    Position* positions = static_cast<Position*>(archetype.GetComponentArray(loc0.chunkIndex, posCol));
    positions[loc0.row] = Position{1.0f, 2.0f, 3.0f};
    positions[loc1.row] = Position{4.0f, 5.0f, 6.0f};
    positions[loc2.row] = Position{7.0f, 8.0f, 9.0f};

    // Verify data
    GEN_ASSERT(positions[loc0.row].x == 1.0f, "Position data mismatch");
    GEN_ASSERT(positions[loc2.row].z == 9.0f, "Position data mismatch");

    // Remove middle entity (swap-back)
    Entity swapped = archetype.RemoveEntity(loc1);
    GEN_ASSERT(archetype.GetEntityCount() == 2, "Should have 2 entities after remove");

    // Verify entity array integrity after swap
    const Entity* entities = archetype.GetEntityArray(loc0.chunkIndex);
    GEN_ASSERT(entities[0] == e0, "First entity should be e0");
    // After swap-back, e2 moved to loc1's position
    if (swapped.IsValid())
    {
        GEN_ASSERT(swapped == e2, "Swapped entity should be e2");
    }

    std::printf("  [Archetype] PASSED\n");
}

static void TestRegistry()
{
    using namespace Genesis::ECS;

    SystemAllocator sysAlloc;
    Registry registry(&sysAlloc);

    // Create entities
    Entity e0 = registry.CreateEntity();
    Entity e1 = registry.CreateEntity();
    Entity e2 = registry.CreateEntity();

    GEN_ASSERT(e0.IsValid(), "e0 should be valid");
    GEN_ASSERT(e1.IsValid(), "e1 should be valid");
    GEN_ASSERT(e2.IsValid(), "e2 should be valid");
    GEN_ASSERT(registry.GetEntityCount() == 3, "Should have 3 entities");
    GEN_ASSERT(registry.IsAlive(e0), "e0 should be alive");

    // Add components
    Position& pos = registry.AddComponent<Position>(e0);
    pos.x = 10.0f;
    pos.y = 20.0f;
    pos.z = 30.0f;

    registry.AddComponent<Velocity>(e0, Velocity{1.0f, 0.0f, 0.0f});
    registry.AddComponent<Position>(e1, Position{100.0f, 200.0f, 300.0f});
    registry.AddComponent<Health>(e1, Health{50, 100});

    // Query components
    GEN_ASSERT(registry.HasComponent<Position>(e0), "e0 should have Position");
    GEN_ASSERT(registry.HasComponent<Velocity>(e0), "e0 should have Velocity");
    GEN_ASSERT(!registry.HasComponent<Health>(e0), "e0 should not have Health");
    GEN_ASSERT(registry.HasComponent<Position>(e1), "e1 should have Position");
    GEN_ASSERT(registry.HasComponent<Health>(e1), "e1 should have Health");
    GEN_ASSERT(!registry.HasComponent<Position>(e2), "e2 should not have Position");

    // Get component values
    Position& gotPos = registry.GetComponent<Position>(e0);
    GEN_ASSERT(gotPos.x == 10.0f, "Position.x mismatch");
    GEN_ASSERT(gotPos.y == 20.0f, "Position.y mismatch");

    const Velocity& gotVel = registry.GetComponent<Velocity>(e0);
    GEN_ASSERT(gotVel.dx == 1.0f, "Velocity.dx mismatch");

    // TryGet
    Position* tryPos = registry.TryGetComponent<Position>(e0);
    GEN_ASSERT(tryPos != nullptr, "TryGet should find Position on e0");
    Health* tryHealth = registry.TryGetComponent<Health>(e0);
    GEN_ASSERT(tryHealth == nullptr, "TryGet should not find Health on e0");

    // Remove component (archetype transition)
    registry.RemoveComponent<Velocity>(e0);
    GEN_ASSERT(!registry.HasComponent<Velocity>(e0), "e0 should no longer have Velocity");
    GEN_ASSERT(registry.HasComponent<Position>(e0), "e0 should still have Position");

    // Verify Position data survived the archetype transition
    Position& posAfterRemove = registry.GetComponent<Position>(e0);
    GEN_ASSERT(posAfterRemove.x == 10.0f, "Position.x should survive remove transition");

    // Destroy entity
    registry.DestroyEntity(e2);
    GEN_ASSERT(!registry.IsAlive(e2), "e2 should be dead");
    GEN_ASSERT(registry.GetEntityCount() == 2, "Should have 2 entities");

    // Generational index: recreated entity gets new generation
    Entity e3 = registry.CreateEntity();
    GEN_ASSERT(e3.index == e2.index, "Recycled index should match e2's");
    GEN_ASSERT(e3.generation == e2.generation + 1, "Generation should be incremented");
    GEN_ASSERT(!registry.IsAlive(e2), "Old e2 handle should still be dead");
    GEN_ASSERT(registry.IsAlive(e3), "New e3 handle should be alive");

    std::printf("  [Registry] PASSED\n");
}

static void TestQuery()
{
    using namespace Genesis::ECS;

    SystemAllocator sysAlloc;
    Registry registry(&sysAlloc);

    // Create entities with different component sets
    constexpr u32 kNumMoving = 100;
    constexpr u32 kNumStatic = 50;

    for (u32 i = 0; i < kNumMoving; ++i)
    {
        Entity e = registry.CreateEntity();
        registry.AddComponent<Position>(e, Position{static_cast<f32>(i), 0.0f, 0.0f});
        registry.AddComponent<Velocity>(e, Velocity{1.0f, 0.0f, 0.0f});
    }

    for (u32 i = 0; i < kNumStatic; ++i)
    {
        Entity e = registry.CreateEntity();
        registry.AddComponent<Position>(e, Position{static_cast<f32>(i + kNumMoving), 0.0f, 0.0f});
        registry.AddComponent<Health>(e, Health{100, 100});
    }

    // Query: all entities with Position + Velocity
    Query<Read<Velocity>, Write<Position>> moveQuery(registry);
    u32 moveCount = moveQuery.Count();
    GEN_ASSERT(moveCount == kNumMoving, "Move query should match kNumMoving entities");

    // ForEach: apply velocity
    moveQuery.ForEach([](const Velocity& vel, Position& pos)
    {
        pos.x += vel.dx;
        pos.y += vel.dy;
        pos.z += vel.dz;
    });

    // Verify ForEach applied correctly
    Query<Read<Position>, Read<Velocity>> verifyQuery(registry);
    u32 verified = 0;
    verifyQuery.ForEach([&verified](const Position& pos, const Velocity& vel)
    {
        (void)vel;
        // Each position.x was i, velocity.dx was 1.0f, so now it's i+1
        GEN_ASSERT(pos.x >= 1.0f, "Position.x should have been incremented");
        ++verified;
    });
    GEN_ASSERT(verified == kNumMoving, "All moving entities should have been verified");

    // Query: all entities with Position + Health (no Velocity match)
    Query<Read<Position>, Read<Health>> healthQuery(registry);
    u32 healthCount = healthQuery.Count();
    GEN_ASSERT(healthCount == kNumStatic, "Health query should match kNumStatic entities");

    // ForEach with Entity
    u32 entityCount = 0;
    moveQuery.ForEachWithEntity([&entityCount](Entity e, const Velocity& vel, Position& pos)
    {
        (void)vel;
        (void)pos;
        GEN_ASSERT(e.IsValid(), "Entity should be valid in ForEachWithEntity");
        ++entityCount;
    });
    GEN_ASSERT(entityCount == kNumMoving, "ForEachWithEntity should iterate all moving entities");

    std::printf("  [Query] PASSED (matched %u moving, %u static)\n", kNumMoving, kNumStatic);
}

static void TestCommandBuffer()
{
    using namespace Genesis::ECS;

    SystemAllocator sysAlloc;
    Registry registry(&sysAlloc);

    // Create entity directly
    Entity e0 = registry.CreateEntity();
    registry.AddComponent<Position>(e0, Position{5.0f, 5.0f, 5.0f});

    // Record deferred commands
    CommandBuffer cmdBuf(&sysAlloc);

    cmdBuf.DestroyEntity(e0);

    GEN_ASSERT(cmdBuf.GetCommandCount() == 1, "Should have 1 command");
    GEN_ASSERT(!cmdBuf.IsEmpty(), "Should not be empty");

    // Entity is still alive before playback
    GEN_ASSERT(registry.IsAlive(e0), "e0 should still be alive before playback");

    // Playback
    cmdBuf.Playback(registry);

    // Entity is dead after playback
    GEN_ASSERT(!registry.IsAlive(e0), "e0 should be dead after playback");
    GEN_ASSERT(cmdBuf.IsEmpty(), "CommandBuffer should be empty after playback");

    // Test deferred add
    Entity e1 = registry.CreateEntity();
    CommandBuffer cmdBuf2(&sysAlloc);
    cmdBuf2.AddComponent<Position>(e1, Position{42.0f, 0.0f, 0.0f});
    cmdBuf2.Playback(registry);

    GEN_ASSERT(registry.HasComponent<Position>(e1), "e1 should have Position after deferred add");
    Position& p = registry.GetComponent<Position>(e1);
    GEN_ASSERT(p.x == 42.0f, "Deferred position.x should be 42");

    // Test deferred remove
    CommandBuffer cmdBuf3(&sysAlloc);
    cmdBuf3.RemoveComponent<Position>(e1);
    cmdBuf3.Playback(registry);

    GEN_ASSERT(!registry.HasComponent<Position>(e1), "e1 should not have Position after deferred remove");

    std::printf("  [CommandBuffer] PASSED\n");
}

// Test systems for SystemScheduler
struct MovementSystem : public Genesis::ECS::System
{
    u32 updateCount = 0;

    MovementSystem()
    {
        SetName("MovementSystem");
        DeclareRead<Velocity>();
        DeclareWrite<Position>();
    }

    void Update(f32 deltaTime, Genesis::ECS::Registry& registry, Genesis::ECS::CommandBuffer& cmdBuf) override
    {
        (void)cmdBuf;
        Genesis::ECS::Query<Genesis::ECS::Read<Velocity>, Genesis::ECS::Write<Position>> query(registry);
        query.ForEach([deltaTime](const Velocity& vel, Position& pos)
        {
            pos.x += vel.dx * deltaTime;
            pos.y += vel.dy * deltaTime;
            pos.z += vel.dz * deltaTime;
        });
        ++updateCount;
    }
};

struct HealthSystem : public Genesis::ECS::System
{
    u32 updateCount = 0;

    HealthSystem()
    {
        SetName("HealthSystem");
        DeclareWrite<Health>();
    }

    void Update(f32 deltaTime, Genesis::ECS::Registry& registry, Genesis::ECS::CommandBuffer& cmdBuf) override
    {
        (void)deltaTime;
        (void)cmdBuf;
        Genesis::ECS::Query<Genesis::ECS::Write<Health>> query(registry);
        query.ForEach([](Health& h)
        {
            if (h.current > 0)
            {
                h.current -= 1; // Damage per frame
            }
        });
        ++updateCount;
    }
};

struct ReadOnlyPositionSystem : public Genesis::ECS::System
{
    u32 updateCount = 0;

    ReadOnlyPositionSystem()
    {
        SetName("ReadOnlyPositionSystem");
        DeclareRead<Position>();
    }

    void Update(f32 deltaTime, Genesis::ECS::Registry& registry, Genesis::ECS::CommandBuffer& cmdBuf) override
    {
        (void)deltaTime;
        (void)cmdBuf;
        Genesis::ECS::Query<Genesis::ECS::Read<Position>> query(registry);
        u32 count = 0;
        query.ForEach([&count](const Position& pos)
        {
            (void)pos;
            ++count;
        });
        ++updateCount;
    }
};

static void TestSystem()
{
    using namespace Genesis::ECS;

    MovementSystem moveSys;
    GEN_ASSERT(moveSys.GetAccessCount() == 2, "MovementSystem should have 2 accesses");
    GEN_ASSERT(std::strcmp(moveSys.GetName(), "MovementSystem") == 0, "Name should be MovementSystem");

    const ComponentAccess* accesses = moveSys.GetAccesses();
    // First access: Read<Velocity>
    GEN_ASSERT(accesses[0].typeId == GetTypeId<Velocity>(), "First access should be Velocity");
    GEN_ASSERT(accesses[0].readOnly == true, "First access should be read-only");
    // Second access: Write<Position>
    GEN_ASSERT(accesses[1].typeId == GetTypeId<Position>(), "Second access should be Position");
    GEN_ASSERT(accesses[1].readOnly == false, "Second access should be read-write");

    std::printf("  [System] PASSED\n");
}

static void TestSystemScheduler()
{
    using namespace Genesis::ECS;

    SystemAllocator sysAlloc;

    // Initialize job system
    Genesis::Jobs::JobSystem jobSystem;
    Genesis::Jobs::JobSystemDesc jobDesc{};
    jobDesc.allocator = &sysAlloc;
    jobDesc.workerCount = 2;
    jobDesc.jobPoolCapacity = 1024;
    jobDesc.queueCapacity = 1024;
    jobSystem.Initialize(jobDesc);

    // Create registry with entities
    Registry registry(&sysAlloc);

    constexpr u32 kEntityCount = 1000;
    for (u32 i = 0; i < kEntityCount; ++i)
    {
        Entity e = registry.CreateEntity();
        registry.AddComponent<Position>(e, Position{0.0f, 0.0f, 0.0f});
        registry.AddComponent<Velocity>(e, Velocity{1.0f, 2.0f, 3.0f});
        if (i % 3 == 0)
        {
            registry.AddComponent<Health>(e, Health{100, 100});
        }
    }

    // Create systems
    MovementSystem moveSys;
    HealthSystem healthSys;
    ReadOnlyPositionSystem readPosSys;

    // Create scheduler
    SystemScheduler scheduler(&sysAlloc, &jobSystem);
    scheduler.RegisterSystem(&moveSys);
    scheduler.RegisterSystem(&healthSys);
    scheduler.RegisterSystem(&readPosSys);

    // Build dependency graph
    scheduler.Build();
    GEN_ASSERT(scheduler.IsBuilt(), "Scheduler should be built");
    GEN_ASSERT(scheduler.GetSystemCount() == 3, "Should have 3 systems");
    GEN_ASSERT(scheduler.GetStageCount() > 0, "Should have at least 1 stage");

    // Execute 10 frames
    constexpr u32 kFrames = 10;
    for (u32 frame = 0; frame < kFrames; ++frame)
    {
        scheduler.Execute(1.0f / 60.0f, registry);
        jobSystem.ResetPool();
    }

    GEN_ASSERT(moveSys.updateCount == kFrames, "MovementSystem should have updated kFrames times");
    GEN_ASSERT(healthSys.updateCount == kFrames, "HealthSystem should have updated kFrames times");
    GEN_ASSERT(readPosSys.updateCount == kFrames, "ReadOnlyPositionSystem should have updated kFrames times");

    // Verify movement system worked: positions should have moved
    Query<Read<Position>, Read<Velocity>> verifyQuery(registry);
    u32 verified = 0;
    f32 expectedDt = 1.0f / 60.0f;
    verifyQuery.ForEach([&verified, expectedDt, kFrames](const Position& pos, const Velocity& vel)
    {
        f32 expectedX = vel.dx * expectedDt * kFrames;
        f32 diff = pos.x - expectedX;
        if (diff < 0) diff = -diff;
        GEN_ASSERT(diff < 0.001f, "Position.x should match expected movement");
        ++verified;
    });
    GEN_ASSERT(verified == kEntityCount, "All entities should be verified");

    // Verify health system worked: health should have decreased
    Query<Read<Health>> healthVerify(registry);
    healthVerify.ForEach([kFrames](const Health& h)
    {
        GEN_ASSERT(h.current == 100 - static_cast<i32>(kFrames), "Health should have decreased");
    });

    jobSystem.Shutdown();

    std::printf("  [SystemScheduler] PASSED (%u entities, %u systems, %u stages, %u frames)\n",
        kEntityCount, scheduler.GetSystemCount(), scheduler.GetStageCount(), kFrames);
}

static void TestECSScaleAndPerformance()
{
    using namespace Genesis::ECS;

    SystemAllocator sysAlloc;
    Registry registry(&sysAlloc);

    // Create 100K entities with Position + Velocity
    constexpr u32 kLargeCount = 100000;
    for (u32 i = 0; i < kLargeCount; ++i)
    {
        Entity e = registry.CreateEntity();
        registry.AddComponent<Position>(e, Position{static_cast<f32>(i), 0.0f, 0.0f});
        registry.AddComponent<Velocity>(e, Velocity{1.0f, 0.0f, 0.0f});
    }

    GEN_ASSERT(registry.GetEntityCount() == kLargeCount, "Should have 100K entities");

    // Iterate all 100K with a query
    Query<Read<Velocity>, Write<Position>> moveQuery(registry);
    GEN_ASSERT(moveQuery.Count() == kLargeCount, "Query should match 100K entities");

    u32 iterated = 0;
    moveQuery.ForEach([&iterated](const Velocity& vel, Position& pos)
    {
        pos.x += vel.dx;
        ++iterated;
    });
    GEN_ASSERT(iterated == kLargeCount, "Should iterate all 100K entities");

    std::printf("  [ECS Scale] PASSED (%u entities created + queried)\n", kLargeCount);
}

static void TestSceneSystemPhase13()
{
    using namespace Genesis::ECS;
    using namespace Genesis::Scene;

    SystemAllocator sysAlloc;

    SceneManager sceneManager(&sysAlloc);
    auto worldAResult = sceneManager.CreateWorld("Phase13_WorldA");
    auto worldBResult = sceneManager.CreateWorld("Phase13_WorldB");

    GEN_ASSERT(worldAResult.IsOk(), "Phase13: failed to create world A");
    GEN_ASSERT(worldBResult.IsOk(), "Phase13: failed to create world B");

    World* worldA = worldAResult.Value();
    World* worldB = worldBResult.Value();

    auto beginTransition = sceneManager.BeginTransition(worldB);
    GEN_ASSERT(beginTransition.IsOk(), "Phase13: BeginTransition should succeed");
    sceneManager.CommitTransition();
    GEN_ASSERT(sceneManager.GetActiveWorld() == worldB, "Phase13: active world should be world B");

    Registry& registry = worldB->GetRegistry();

    Entity rootEntity = registry.CreateEntity();
    TransformComponent rootTransform{};
    rootTransform.localPosition = Vec3(2.0f, 0.0f, 0.0f);
    registry.AddComponent<TransformComponent>(rootEntity, rootTransform);

    Entity childEntity = registry.CreateEntity();
    TransformComponent childTransform{};
    childTransform.localPosition = Vec3(1.0f, 0.0f, 0.0f);
    childTransform.parent = rootEntity;
    registry.AddComponent<TransformComponent>(childEntity, childTransform);

    Entity cameraEntity = registry.CreateEntity();
    CameraComponent cameraComp{};
    cameraComp.isActive = true;
    cameraComp.camera.position = Vec3(0.0f, 2.0f, 6.0f);
    registry.AddComponent<CameraComponent>(cameraEntity, cameraComp);

    Prefab prefab(&sysAlloc, "Phase13Prefab");
    PrefabEntityTemplate& prefabRoot = prefab.AddEntityTemplate();
    prefabRoot.hasTransform = true;
    prefabRoot.transform.localPosition = Vec3(5.0f, 0.0f, 0.0f);

    PrefabEntityTemplate& prefabChild = prefab.AddEntityTemplate();
    prefabChild.hasTransform = true;
    prefabChild.parentTemplateIndex = 0;
    prefabChild.transform.localPosition = Vec3(0.0f, 1.0f, 0.0f);

    auto prefabInstantiate = prefab.Instantiate(*worldB);
    GEN_ASSERT(prefabInstantiate.IsOk(), "Phase13: prefab instantiation should succeed");
    GEN_ASSERT(prefabInstantiate.Value().Size() == 2, "Phase13: prefab should instantiate two entities");

    TransformSystem transformSystem;
    transformSystem.Initialize();

    CommandBuffer cmdBuf(&sysAlloc);
    transformSystem.Update(0.0f, registry, cmdBuf);

    const TransformComponent& childAfter = registry.GetComponent<TransformComponent>(childEntity);
    Vec3 childWorldPos = childAfter.worldMatrix.GetTranslation();
    GEN_ASSERT(childWorldPos.ApproxEqual(Vec3(3.0f, 0.0f, 0.0f), 0.001f),
        "Phase13: child world transform should include parent translation");

    const Array<Entity>& prefabEntities = prefabInstantiate.Value();
    const TransformComponent& prefabChildAfter = registry.GetComponent<TransformComponent>(prefabEntities[1]);
    Vec3 prefabWorldPos = prefabChildAfter.worldMatrix.GetTranslation();
    GEN_ASSERT(prefabWorldPos.ApproxEqual(Vec3(5.0f, 1.0f, 0.0f), 0.001f),
        "Phase13: prefab child world transform should include prefab root");

    SceneSerializer serializer(&sysAlloc);
    auto saveResult = serializer.SaveWorld(*worldB, "phase13_scene_test.genscene");
    GEN_ASSERT(saveResult.IsOk(), "Phase13: scene save should succeed");

    auto loadResult = serializer.LoadWorld(*worldA, "phase13_scene_test.genscene");
    GEN_ASSERT(loadResult.IsOk(), "Phase13: scene load should succeed");

    Registry& loadedRegistry = worldA->GetRegistry();
    CommandBuffer loadedCmdBuf(&sysAlloc);
    transformSystem.Update(0.0f, loadedRegistry, loadedCmdBuf);

    Query<Read<TransformComponent>> loadedTransformQuery(loadedRegistry);
    Query<Read<CameraComponent>> loadedCameraQuery(loadedRegistry);

    GEN_ASSERT(loadedTransformQuery.Count() == 4, "Phase13: loaded world should have 4 transform entities");
    GEN_ASSERT(loadedCameraQuery.Count() == 1, "Phase13: loaded world should have 1 camera");
    GEN_ASSERT(worldA->IsActive(), "Phase13: loaded world active state should round-trip");

    transformSystem.Shutdown();

    std::printf("  [Scene] PASSED (world, transform hierarchy, prefab, save/load, manager)\n");
}

static bool HasArg(int argc, char* argv[], const char* arg)
{
    for (int i = 1; i < argc; ++i)
    {
        if (std::strcmp(argv[i], arg) == 0)
        {
            return true;
        }
    }
    return false;
}

static void RunInteractiveSandbox(int argc, char* argv[])
{
    namespace GRT = Genesis::Runtime;

    // ── Phase 11: Engine startup via EngineContext API ───────────────────

    // 1. Load configuration (defaults, then file, then command-line overrides)
    GRT::EngineConfig config = GRT::EngineConfig::LoadFromFile("engine.cfg");
    config.windowTitle = "Genesis - Sandbox (Phase 11)";
    config.ApplyCommandLineOverrides(argc, argv);

    // 2. Initialize all modules in dependency order via ModuleManager
    GRT::ModuleManager modules;
    GRT::EngineContext ctx = modules.Initialize(config);

    // 3. Register ECS systems (including transform propagation and ECS->Renderer bridge)
    Genesis::Scene::TransformSystem transformSystem;
    transformSystem.Initialize();

    Genesis::Scene::AnimatorSystem animatorSystem;
    animatorSystem.Initialize();

    Genesis::Scene::AnimationSystem animationSystem;
    animationSystem.Initialize();

    GRT::RenderPrepSystem renderPrepSystem;
    renderPrepSystem.Initialize();
    ctx.renderPrepSystem = &renderPrepSystem;
    ctx.scheduler->RegisterSystem(&transformSystem);
    ctx.scheduler->RegisterSystem(&animatorSystem);
    ctx.scheduler->RegisterSystem(&animationSystem);
    ctx.scheduler->RegisterSystem(&renderPrepSystem);
    ctx.scheduler->RegisterSystem(ctx.cameraSystem);
    ctx.scheduler->Build();

    // 4. Ensure at least one camera entity exists.
    //    Phase 14 default/startup scenes may already provide one.
    Genesis::ECS::Query<Genesis::ECS::Read<Genesis::Scene::CameraComponent>> cameraQuery(*ctx.registry);
    if (cameraQuery.Count() == 0)
    {
        Genesis::ECS::Entity cameraEntity = ctx.registry->CreateEntity();
        auto& camComp = ctx.registry->AddComponent<Genesis::Scene::CameraComponent>(cameraEntity);
        camComp.isActive = true;
        if (ctx.flyCamera)
        {
            camComp.camera = ctx.flyCamera->GetCamera();
        }
    }

    std::printf("Interactive sandbox running (Phase 11: Runtime & Main Loop).\n");
    std::printf("Engine startup, main loop, and shutdown managed by EngineContext.\n");
    std::printf("ECS systems execute in parallel via SystemScheduler + JobSystem.\n");
    std::printf("Rendering driven by declarative frame graph (Phase 9).\n");
    std::printf("Camera: WASD + right-click mouse look, Q/E up/down, Shift sprint.\n");

    // 5. Run the main loop (blocks until quit)
    GRT::MainLoop mainLoop;
    mainLoop.Initialize(ctx);
    mainLoop.Run();
    mainLoop.Shutdown();

    // 6. Clean shutdown in reverse order
    renderPrepSystem.Shutdown();
    animatorSystem.Shutdown();
    animationSystem.Shutdown();
    transformSystem.Shutdown();
    modules.Shutdown();
}

// ── Entry Point ─────────────────────────────────────────────────────────────

int main(int argc, char* argv[])
{
    const bool runTests = HasArg(argc, argv, "--run-tests") || HasArg(argc, argv, "--tests-only");

    if (!runTests)
    {
        std::printf("Genesis Engine - Sandbox (interactive mode)\n");
        std::printf("Tip: use --run-tests (or --tests-only) to run validation suites.\n\n");
        RunInteractiveSandbox(argc, argv);
        return 0;
    }

    std::printf("Genesis Engine - Sandbox\n");
    std::printf("Phase 1: Core Types & Memory\n\n");

    std::printf("Running Phase 1 validation tests...\n");
    TestTypes();
    TestMathCommon();
    TestResult();
    TestLinearAllocator();
    TestStackAllocator();
    TestPoolAllocator();
    TestFrameAllocator();
    TestSystemAllocator();
    std::printf("All Phase 1 tests PASSED.\n\n");

    std::printf("Phase 2: Core Containers & Utilities\n\n");
    std::printf("Running Phase 2 validation tests...\n");
    TestSpan();
    TestFixedArray();
    TestArray();
    TestHashMap();
    TestSparseSet();
    TestRingBuffer();
    TestStringView();
    TestStringId();
    TestString();
    std::printf("All Phase 2 tests PASSED.\n\n");

    std::printf("Phase 3: Logging & Math\n\n");
    std::printf("Running Phase 3 validation tests...\n");
    TestLogging();
    TestMathCommonExtended();
    TestVec2();
    TestVec3();
    TestVec4();
    TestMat4x4();
    TestQuat();
    TestGeometricPrimitives();
    TestFrustum();
    TestTRSMatrix();
    std::printf("All Phase 3 tests PASSED.\n\n");

    std::printf("Phase 4: Platform Abstraction\n\n");
    std::printf("Running Phase 4 validation tests...\n");
    TestTimer();
    TestThreading();
    TestFileSystem();
    TestWindowAndInput();
    TestPlatformFacade();
    std::printf("All Phase 4 tests PASSED.\n\n");

    std::printf("Phase 9: Frame Graph\n\n");
    std::printf("  [FrameGraph] FrameGraphBuilder compiles to topological order.\n");
    std::printf("  [FrameGraph] Barriers auto-inserted between passes.\n");
    std::printf("  [FrameGraph] Transient resources allocated from pooled VkImages (aliasing).\n");
    std::printf("  [FrameGraph] Phase 8 bindless quad + Phase 7 triangle migrated to frame graph.\n");
    std::printf("  [FrameGraph] NOTED (visual validation requires interactive window - see RunInteractiveSandbox).\n\n");

    std::printf("Phase 10: ECS Core\n\n");
    TestEntity();
    TestComponentInfo();
    TestArchetype();
    TestRegistry();
    TestQuery();
    TestCommandBuffer();
    TestSystem();
    TestSystemScheduler();
    TestECSScaleAndPerformance();
    std::printf("All Phase 10 tests PASSED.\n\n");

    std::printf("Phase 11: Runtime & Main Loop\n\n");
    std::printf("  [Runtime] EngineConfig loads from file + command-line overrides.\n");
    std::printf("  [Runtime] EngineContext is the sole system composition point (R-ARCH-10).\n");
    std::printf("  [Runtime] ModuleManager initializes/shuts down systems in dependency order.\n");
    std::printf("  [Runtime] MainLoop: fixed timestep (60Hz) + variable update + render.\n");
    std::printf("  [Runtime] RenderPrepSystem bridges ECS -> Renderer (R-ARCH-06).\n");
    std::printf("  [Runtime] NOTED (interactive validation - see RunInteractiveSandbox).\n\n");

    std::printf("Phase 13: Scene System\n\n");
    TestSceneSystemPhase13();
    std::printf("All Phase 13 tests PASSED.\n\n");

    std::printf("All tests PASSED.\n");

    if (!HasArg(argc, argv, "--tests-only"))
    {
        RunInteractiveSandbox(argc, argv);
    }

    return 0;
}
