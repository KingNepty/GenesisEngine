#pragma once

/// @file SparseSet.h
/// @brief Dense+sparse array for O(1) add/remove/contains with cache-friendly iteration.
/// @details SparseSet<T> maps sparse u32 indices to densely packed data.
///          Used as the foundation for ECS component storage. Iteration is
///          contiguous and cache-friendly. Add, remove, and contains are O(1).

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Memory/Allocator.h>

#include <new>
#include <type_traits>
#include <cstring>

namespace Genesis
{

/// @brief Dense+sparse array mapping u32 indices to packed data.
///
/// Maintains two parallel arrays:
/// - **Sparse**: maps an entity/ID index to its position in the dense array.
/// - **Dense**: stores entity indices contiguously alongside packed data.
///
/// Removal uses swap-back to keep the dense array tightly packed.
/// All memory managed through an explicit Allocator*. Move-only.
///
/// @tparam T The data type stored alongside each index entry.
template<typename T>
class SparseSet
{
public:
    /// @brief Sentinel value for empty sparse slots.
    static constexpr u32 kInvalid = ~u32(0);

    /// @brief Minimum initial capacity for sparse and dense arrays.
    static constexpr usize kMinCapacity = 16;

    // ── Construction / Destruction ──────────────────────────────────────────

    /// @brief Constructs an empty sparse set backed by the given allocator.
    /// @param allocator Memory allocator. Must outlive the sparse set.
    explicit SparseSet(Core::Memory::Allocator* allocator)
        : m_allocator(allocator)
    {
        GEN_ASSERT(allocator != nullptr, "SparseSet — allocator must not be null");
    }

    /// @brief Destroys all data and frees storage.
    ~SparseSet()
    {
        DestroyAllData();
        DeallocateAll();
    }

    // ── Move-Only ───────────────────────────────────────────────────────────

    SparseSet(SparseSet&& other) noexcept
        : m_allocator(other.m_allocator)
        , m_sparse(other.m_sparse)
        , m_dense(other.m_dense)
        , m_data(other.m_data)
        , m_sparseCapacity(other.m_sparseCapacity)
        , m_denseCapacity(other.m_denseCapacity)
        , m_size(other.m_size)
    {
        other.m_sparse         = nullptr;
        other.m_dense          = nullptr;
        other.m_data           = nullptr;
        other.m_sparseCapacity = 0;
        other.m_denseCapacity  = 0;
        other.m_size           = 0;
    }

    SparseSet& operator=(SparseSet&& other) noexcept
    {
        if (this != &other)
        {
            DestroyAllData();
            DeallocateAll();

            m_allocator      = other.m_allocator;
            m_sparse         = other.m_sparse;
            m_dense          = other.m_dense;
            m_data           = other.m_data;
            m_sparseCapacity = other.m_sparseCapacity;
            m_denseCapacity  = other.m_denseCapacity;
            m_size           = other.m_size;

            other.m_sparse         = nullptr;
            other.m_dense          = nullptr;
            other.m_data           = nullptr;
            other.m_sparseCapacity = 0;
            other.m_denseCapacity  = 0;
            other.m_size           = 0;
        }
        return *this;
    }

    SparseSet(const SparseSet&) = delete;
    SparseSet& operator=(const SparseSet&) = delete;

    // ── Capacity / Info ─────────────────────────────────────────────────────

    /// @brief Returns the number of active entries.
    [[nodiscard]] usize Size() const { return m_size; }

    /// @brief Returns true if the set contains no entries.
    [[nodiscard]] bool IsEmpty() const { return m_size == 0; }

    /// @brief Returns the current dense array capacity.
    [[nodiscard]] usize DenseCapacity() const { return m_denseCapacity; }

    /// @brief Returns the current sparse array capacity (max sparse index + 1).
    [[nodiscard]] usize SparseCapacity() const { return m_sparseCapacity; }

    // ── Queries ─────────────────────────────────────────────────────────────

    /// @brief Checks if the given sparse index exists in the set.
    /// @param index The sparse index to look up.
    /// @return true if the index is in the set.
    [[nodiscard]] bool Contains(u32 index) const
    {
        if (index >= m_sparseCapacity)
        {
            return false;
        }
        u32 denseIdx = m_sparse[index];
        return denseIdx < m_size && m_dense[denseIdx] == index;
    }

    /// @brief Retrieves the data associated with a sparse index. Asserts existence.
    /// @param index The sparse index.
    /// @return Reference to the associated data.
    [[nodiscard]] T& Get(u32 index)
    {
        GEN_ASSERT(Contains(index), "SparseSet::Get() — index not in set");
        return m_data[m_sparse[index]];
    }

    /// @brief Retrieves the data associated with a sparse index (const). Asserts existence.
    /// @param index The sparse index.
    /// @return Const reference to the associated data.
    [[nodiscard]] const T& Get(u32 index) const
    {
        GEN_ASSERT(Contains(index), "SparseSet::Get() — index not in set");
        return m_data[m_sparse[index]];
    }

    /// @brief Returns a pointer to the data, or nullptr if not found.
    /// @param index The sparse index.
    [[nodiscard]] T* TryGet(u32 index)
    {
        if (!Contains(index))
        {
            return nullptr;
        }
        return &m_data[m_sparse[index]];
    }

    /// @brief Returns a const pointer to the data, or nullptr if not found.
    /// @param index The sparse index.
    [[nodiscard]] const T* TryGet(u32 index) const
    {
        if (!Contains(index))
        {
            return nullptr;
        }
        return &m_data[m_sparse[index]];
    }

    // ── Dense Array Access (for iteration) ──────────────────────────────────

    /// @brief Returns a pointer to the dense index array.
    [[nodiscard]] const u32* DenseIndices() const { return m_dense; }

    /// @brief Returns a pointer to the packed data array.
    [[nodiscard]] T* DataArray() { return m_data; }

    /// @brief Returns a const pointer to the packed data array.
    [[nodiscard]] const T* DataArray() const { return m_data; }

    // ── Modifiers ───────────────────────────────────────────────────────────

    /// @brief Adds a sparse index with associated data. Asserts not already present.
    /// @param index The sparse index.
    /// @param value The data to associate with this index.
    /// @return Reference to the stored data.
    T& Add(u32 index, const T& value)
    {
        GEN_ASSERT(!Contains(index), "SparseSet::Add() — index already in set");
        EnsureSparseCapacity(index + 1);
        EnsureDenseCapacity(m_size + 1);

        m_sparse[index] = static_cast<u32>(m_size);
        m_dense[m_size]  = index;
        new (m_data + m_size) T(value);

        ++m_size;
        return m_data[m_size - 1];
    }

    /// @brief Adds a sparse index with move-constructed data. Asserts not already present.
    /// @param index The sparse index.
    /// @param value The data to move-associate with this index.
    /// @return Reference to the stored data.
    T& Add(u32 index, T&& value)
    {
        GEN_ASSERT(!Contains(index), "SparseSet::Add() — index already in set");
        EnsureSparseCapacity(index + 1);
        EnsureDenseCapacity(m_size + 1);

        m_sparse[index] = static_cast<u32>(m_size);
        m_dense[m_size]  = index;
        new (m_data + m_size) T(static_cast<T&&>(value));

        ++m_size;
        return m_data[m_size - 1];
    }

    /// @brief Constructs data in-place for the given sparse index.
    /// @tparam Args Constructor argument types.
    /// @param index The sparse index.
    /// @param args Arguments forwarded to T's constructor.
    /// @return Reference to the stored data.
    template<typename... Args>
    T& Emplace(u32 index, Args&&... args)
    {
        GEN_ASSERT(!Contains(index), "SparseSet::Emplace() — index already in set");
        EnsureSparseCapacity(index + 1);
        EnsureDenseCapacity(m_size + 1);

        m_sparse[index] = static_cast<u32>(m_size);
        m_dense[m_size]  = index;
        new (m_data + m_size) T(static_cast<Args&&>(args)...);

        ++m_size;
        return m_data[m_size - 1];
    }

    /// @brief Removes the entry for the given sparse index. Swap-back maintains density.
    /// @param index The sparse index to remove.
    void Remove(u32 index)
    {
        GEN_ASSERT(Contains(index), "SparseSet::Remove() — index not in set");

        u32 denseIdx = m_sparse[index];
        u32 lastDenseIdx = static_cast<u32>(m_size - 1);

        if (denseIdx != lastDenseIdx)
        {
            // Move last element into the gap
            u32 lastSparseIdx = m_dense[lastDenseIdx];

            if constexpr (std::is_trivially_copyable_v<T>)
            {
                std::memcpy(m_data + denseIdx, m_data + lastDenseIdx, sizeof(T));
            }
            else
            {
                m_data[denseIdx] = static_cast<T&&>(m_data[lastDenseIdx]);
            }
            m_dense[denseIdx]         = lastSparseIdx;
            m_sparse[lastSparseIdx]   = denseIdx;
        }

        // Destroy the last element (now either the moved-from or the only one)
        if constexpr (!std::is_trivially_destructible_v<T>)
        {
            m_data[lastDenseIdx].~T();
        }

        m_sparse[index] = kInvalid;
        --m_size;
    }

    /// @brief Removes all entries. Does not release storage.
    void Clear()
    {
        DestroyAllData();
        // Reset sparse array entries
        if (m_sparse)
        {
            std::memset(m_sparse, 0xFF, m_sparseCapacity * sizeof(u32)); // kInvalid = 0xFFFFFFFF
        }
        m_size = 0;
    }

    // ── Iterator Support (range-based for iterates over dense data) ─────────

    [[nodiscard]] T* begin() { return m_data; }
    [[nodiscard]] T* end() { return m_data + m_size; }
    [[nodiscard]] const T* begin() const { return m_data; }
    [[nodiscard]] const T* end() const { return m_data + m_size; }

private:
    // ── Internal Helpers ────────────────────────────────────────────────────

    /// @brief Ensures the sparse array can hold indices up to (minCapacity - 1).
    void EnsureSparseCapacity(usize minCapacity)
    {
        if (minCapacity <= m_sparseCapacity)
        {
            return;
        }

        usize newCapacity = (m_sparseCapacity == 0) ? kMinCapacity : m_sparseCapacity * 2;
        while (newCapacity < minCapacity)
        {
            newCapacity *= 2;
        }

        u32* newSparse = static_cast<u32*>(
            m_allocator->Allocate(sizeof(u32) * newCapacity, alignof(u32)));
        GEN_ASSERT(newSparse != nullptr, "SparseSet — sparse allocation failed");

        // Copy existing sparse data
        if (m_sparse && m_sparseCapacity > 0)
        {
            std::memcpy(newSparse, m_sparse, sizeof(u32) * m_sparseCapacity);
        }
        // Initialize new entries to kInvalid
        std::memset(newSparse + m_sparseCapacity, 0xFF,
                    sizeof(u32) * (newCapacity - m_sparseCapacity));

        if (m_sparse)
        {
            m_allocator->Deallocate(m_sparse);
        }
        m_sparse         = newSparse;
        m_sparseCapacity = newCapacity;
    }

    /// @brief Ensures the dense and data arrays can hold at least minCapacity entries.
    void EnsureDenseCapacity(usize minCapacity)
    {
        if (minCapacity <= m_denseCapacity)
        {
            return;
        }

        usize newCapacity = (m_denseCapacity == 0) ? kMinCapacity : m_denseCapacity * 2;
        while (newCapacity < minCapacity)
        {
            newCapacity *= 2;
        }

        // Grow dense index array
        u32* newDense = static_cast<u32*>(
            m_allocator->Allocate(sizeof(u32) * newCapacity, alignof(u32)));
        GEN_ASSERT(newDense != nullptr, "SparseSet — dense allocation failed");

        if (m_dense && m_size > 0)
        {
            std::memcpy(newDense, m_dense, sizeof(u32) * m_size);
        }

        // Grow data array
        T* newData = static_cast<T*>(
            m_allocator->Allocate(sizeof(T) * newCapacity, alignof(T)));
        GEN_ASSERT(newData != nullptr, "SparseSet — data allocation failed");

        if (m_data && m_size > 0)
        {
            if constexpr (std::is_trivially_copyable_v<T>)
            {
                std::memcpy(newData, m_data, sizeof(T) * m_size);
            }
            else
            {
                for (usize i = 0; i < m_size; ++i)
                {
                    new (newData + i) T(static_cast<T&&>(m_data[i]));
                    m_data[i].~T();
                }
            }
        }

        if (m_dense) m_allocator->Deallocate(m_dense);
        if (m_data)  m_allocator->Deallocate(m_data);

        m_dense        = newDense;
        m_data         = newData;
        m_denseCapacity = newCapacity;
    }

    /// @brief Destroys all active data elements.
    void DestroyAllData()
    {
        if constexpr (!std::is_trivially_destructible_v<T>)
        {
            for (usize i = 0; i < m_size; ++i)
            {
                m_data[i].~T();
            }
        }
    }

    /// @brief Frees all allocated memory.
    void DeallocateAll()
    {
        if (m_sparse) { m_allocator->Deallocate(m_sparse); m_sparse = nullptr; }
        if (m_dense)  { m_allocator->Deallocate(m_dense);  m_dense  = nullptr; }
        if (m_data)   { m_allocator->Deallocate(m_data);   m_data   = nullptr; }
        m_sparseCapacity = 0;
        m_denseCapacity  = 0;
    }

    Core::Memory::Allocator* m_allocator      = nullptr;
    u32*                     m_sparse         = nullptr; // sparse[sparseIdx] -> denseIdx
    u32*                     m_dense          = nullptr; // dense[denseIdx] -> sparseIdx
    T*                       m_data           = nullptr; // data[denseIdx] -> T (parallel)
    usize                    m_sparseCapacity = 0;
    usize                    m_denseCapacity  = 0;
    usize                    m_size           = 0;
};

} // namespace Genesis
