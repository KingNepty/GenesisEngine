/// @file SystemAllocator.cpp
/// @brief Implementation of SystemAllocator.

#include <Genesis/Core/Memory/SystemAllocator.h>

#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Math/MathCommon.h>

#include <cstdio>
#include <cstdlib>

#if defined(_MSC_VER)
    #include <malloc.h>  // _aligned_malloc, _aligned_free
#endif

namespace Genesis::Core::Memory
{

// ── Platform-specific aligned allocation ────────────────────────────────────

namespace
{

[[nodiscard]] void* AlignedMalloc(usize size, usize alignment)
{
#if defined(_MSC_VER)
    return _aligned_malloc(size, alignment);
#else
    void* ptr = nullptr;
    if (posix_memalign(&ptr, alignment, size) != 0)
    {
        return nullptr;
    }
    return ptr;
#endif
}

void AlignedFree(void* ptr)
{
#if defined(_MSC_VER)
    _aligned_free(ptr);
#else
    free(ptr);
#endif
}

} // anonymous namespace

// ── SystemAllocator Implementation ──────────────────────────────────────────

SystemAllocator::~SystemAllocator()
{
#if defined(GEN_DEBUG)
    if (m_allocationCount > 0)
    {
        ReportLeaks();
    }
#endif
}

[[nodiscard]] void* SystemAllocator::Allocate(usize size, usize alignment)
{
    GEN_ASSERT(size > 0, "SystemAllocator: zero-size allocation");
    GEN_ASSERT(IsPowerOfTwo(alignment), "SystemAllocator: alignment must be power of 2");

    // Ensure minimum alignment
    alignment = Max(alignment, kDefaultAlignment);

    void* ptr = AlignedMalloc(size, alignment);
    if (!ptr) [[unlikely]]
    {
        GEN_ASSERT(false, "SystemAllocator: allocation failed");
        return nullptr;
    }

    m_allocationCount++;
    m_allocatedBytes += size;

#if defined(GEN_DEBUG)
    // Track allocation for leak detection
    if (m_recordCount < kMaxTrackedAllocations)
    {
        AllocationRecord& record = m_records[m_recordCount];
        record.ptr       = ptr;
        record.size      = size;
        record.alignment = alignment;
        record.ordinal   = m_nextOrdinal++;
        m_recordCount++;
    }
    else
    {
        std::fprintf(stderr,
            "[SystemAllocator] WARNING: debug tracking capacity exceeded (%zu allocations)\n",
            kMaxTrackedAllocations);
    }
#endif

    return ptr;
}

void SystemAllocator::Deallocate(void* ptr)
{
    if (!ptr) [[unlikely]]
    {
        return;
    }

#if defined(GEN_DEBUG)
    // Find and remove from tracking
    bool found = false;
    for (usize i = 0; i < m_recordCount; ++i)
    {
        if (m_records[i].ptr == ptr)
        {
            m_allocatedBytes -= m_records[i].size;

            // Swap with last element for O(1) removal
            m_records[i] = m_records[m_recordCount - 1];
            m_recordCount--;
            found = true;
            break;
        }
    }
    GEN_ASSERT(found, "SystemAllocator: deallocating unknown pointer");
#endif

    m_allocationCount--;
    AlignedFree(ptr);
}

void SystemAllocator::Reset()
{
    GEN_ASSERT(false, "SystemAllocator: Reset() is not supported. Deallocate individually.");
}

[[nodiscard]] usize SystemAllocator::GetAllocationCount() const
{
    return m_allocationCount;
}

[[nodiscard]] usize SystemAllocator::GetAllocatedBytes() const
{
    return m_allocatedBytes;
}

void SystemAllocator::ReportLeaks() const
{
#if defined(GEN_DEBUG)
    if (m_recordCount == 0)
    {
        return;
    }

    std::fprintf(stderr,
        "\n========================================\n"
        "[SystemAllocator] LEAK REPORT: %zu active allocation(s), %zu bytes\n"
        "========================================\n",
        m_recordCount, m_allocatedBytes);

    for (usize i = 0; i < m_recordCount; ++i)
    {
        const AllocationRecord& record = m_records[i];
        std::fprintf(stderr,
            "  Leak #%zu: ptr=%p, size=%zu, alignment=%zu, ordinal=%zu\n",
            i + 1,
            record.ptr,
            record.size,
            record.alignment,
            record.ordinal);
    }

    std::fprintf(stderr, "========================================\n\n");
    std::fflush(stderr);
#endif
}

} // namespace Genesis::Core::Memory
