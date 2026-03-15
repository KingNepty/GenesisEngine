#pragma once

/// @file HashMap.h
/// @brief Allocator-aware open-addressing hash map with Robin Hood hashing.
/// @details HashMap<K,V> replaces std::unordered_map throughout the engine.
///          Uses linear probing with Robin Hood displacement for low variance
///          probe lengths. Backward-shift deletion avoids tombstones. All memory
///          managed through explicit Allocator*. Move-only.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Math/MathCommon.h>
#include <Genesis/Core/Memory/Allocator.h>
#include <Genesis/Core/Containers/Hash.h>

#include <new>
#include <type_traits>
#include <cstring>

namespace Genesis
{

/// @brief Allocator-aware open-addressing hash map with Robin Hood hashing.
///
/// Keys are hashed via the HashFn functor (default: Hash<K>). Collisions
/// are resolved by linear probing with Robin Hood displacement — entries
/// with longer probe sequences swap with shorter ones, keeping variance low.
/// Deletion uses backward-shift to avoid tombstone buildup.
///
/// Capacity is always a power of two. Grows at 75% load factor.
/// Move-only; use Clone() for explicit deep copies.
///
/// @tparam K Key type.
/// @tparam V Value type.
/// @tparam HashFn Hash functor. Must provide `u64 operator()(const K&) const`.
template<typename K, typename V, typename HashFn = Hash<K>>
class HashMap
{
public:
    /// @brief Minimum capacity (must be power of 2).
    static constexpr usize kMinCapacity = 16;

    /// @brief Maximum load factor numerator / denominator = 3/4 = 75%.
    static constexpr usize kLoadFactorNum = 3;
    static constexpr usize kLoadFactorDen = 4;

    /// @brief Sentinel PSL value indicating an empty slot.
    static constexpr u32 kEmptyPsl = ~u32(0);

    // ── Slot Storage ────────────────────────────────────────────────────────

    /// @brief Internal slot storing key, value, cached hash, and probe length.
    struct Slot
    {
        K   key;
        V   value;
        u64 hash;
        u32 psl; // Probe Sequence Length. kEmptyPsl = empty.
    };

    // ── Construction / Destruction ──────────────────────────────────────────

    /// @brief Constructs an empty hash map backed by the given allocator.
    /// @param allocator Memory allocator. Must outlive the hash map.
    explicit HashMap(Core::Memory::Allocator* allocator)
        : m_allocator(allocator)
    {
        GEN_ASSERT(allocator != nullptr, "HashMap — allocator must not be null");
    }

    /// @brief Constructs an empty hash map with reserved initial capacity.
    /// @param allocator Memory allocator.
    /// @param initialCapacity Initial slot count (rounded up to power of 2).
    HashMap(Core::Memory::Allocator* allocator, usize initialCapacity)
        : m_allocator(allocator)
    {
        GEN_ASSERT(allocator != nullptr, "HashMap — allocator must not be null");
        if (initialCapacity > 0)
        {
            Reserve(initialCapacity);
        }
    }

    /// @brief Destroys all entries and frees storage.
    ~HashMap()
    {
        DestroyAllSlots();
        DeallocateSlots();
    }

    // ── Move-Only ───────────────────────────────────────────────────────────

    HashMap(HashMap&& other) noexcept
        : m_allocator(other.m_allocator)
        , m_slots(other.m_slots)
        , m_capacity(other.m_capacity)
        , m_size(other.m_size)
    {
        other.m_slots    = nullptr;
        other.m_capacity = 0;
        other.m_size     = 0;
    }

    HashMap& operator=(HashMap&& other) noexcept
    {
        if (this != &other)
        {
            DestroyAllSlots();
            DeallocateSlots();

            m_allocator = other.m_allocator;
            m_slots     = other.m_slots;
            m_capacity  = other.m_capacity;
            m_size      = other.m_size;

            other.m_slots    = nullptr;
            other.m_capacity = 0;
            other.m_size     = 0;
        }
        return *this;
    }

    HashMap(const HashMap&) = delete;
    HashMap& operator=(const HashMap&) = delete;

    // ── Capacity ────────────────────────────────────────────────────────────

    /// @brief Returns the number of key-value pairs stored.
    [[nodiscard]] usize Size() const { return m_size; }

    /// @brief Returns the current number of slots (always power of 2).
    [[nodiscard]] usize Capacity() const { return m_capacity; }

    /// @brief Returns true if the map contains no entries.
    [[nodiscard]] bool IsEmpty() const { return m_size == 0; }

    /// @brief Returns the allocator used by this hash map.
    [[nodiscard]] Core::Memory::Allocator* GetAllocator() const { return m_allocator; }

    /// @brief Ensures capacity for at least minCapacity entries without rehash.
    /// @param minCapacity Minimum number of entries.
    void Reserve(usize minCapacity)
    {
        // Account for load factor: need capacity * 3/4 >= minCapacity
        // So capacity >= minCapacity * 4/3
        usize needed = (minCapacity * kLoadFactorDen + kLoadFactorNum - 1) / kLoadFactorNum;
        needed = Max(needed, kMinCapacity);

        // Round up to power of 2
        usize newCapacity = NextPowerOfTwo(static_cast<u32>(
            Min(needed, static_cast<usize>(0xFFFFFFFFu))));

        if (newCapacity > m_capacity)
        {
            Rehash(newCapacity);
        }
    }

    // ── Lookup ──────────────────────────────────────────────────────────────

    /// @brief Checks if the map contains the given key.
    /// @param key The key to search for.
    /// @return true if the key exists in the map.
    [[nodiscard]] bool Contains(const K& key) const
    {
        return FindSlot(key) != nullptr;
    }

    /// @brief Finds the value associated with the given key.
    /// @param key The key to search for.
    /// @return Pointer to the value, or nullptr if not found.
    [[nodiscard]] V* Find(const K& key)
    {
        Slot* slot = FindSlot(key);
        return slot ? &slot->value : nullptr;
    }

    /// @brief Finds the value associated with the given key (const).
    /// @param key The key to search for.
    /// @return Const pointer to the value, or nullptr if not found.
    [[nodiscard]] const V* Find(const K& key) const
    {
        const Slot* slot = FindSlot(key);
        return slot ? &slot->value : nullptr;
    }

    // ── Insertion ───────────────────────────────────────────────────────────

    /// @brief Inserts or updates a key-value pair.
    /// @param key The key.
    /// @param value The value.
    /// @return Pointer to the inserted/updated value.
    V* Insert(const K& key, const V& value)
    {
        EnsureLoadFactor();
        return InsertInternal(key, value);
    }

    /// @brief Inserts or updates a key-value pair (move value).
    /// @param key The key.
    /// @param value The value to move in.
    /// @return Pointer to the inserted/updated value.
    V* Insert(const K& key, V&& value)
    {
        EnsureLoadFactor();
        return InsertInternal(key, static_cast<V&&>(value));
    }

    /// @brief Inserts a key-value pair only if the key does not already exist.
    /// @param key The key.
    /// @param value The value.
    /// @return Pointer to the existing or newly inserted value.
    V* TryInsert(const K& key, const V& value)
    {
        if (m_capacity > 0)
        {
            Slot* existing = FindSlot(key);
            if (existing)
            {
                return &existing->value;
            }
        }
        EnsureLoadFactor();
        return InsertInternal(key, value);
    }

    // ── Removal ─────────────────────────────────────────────────────────────

    /// @brief Removes the entry with the given key.
    /// @param key The key of the entry to remove.
    /// @return true if the key was found and removed, false otherwise.
    bool Remove(const K& key)
    {
        if (m_capacity == 0)
        {
            return false;
        }

        u64 hash = m_hasher(key);
        usize idx = hash & (m_capacity - 1);
        u32 psl = 0;

        while (true)
        {
            Slot& slot = m_slots[idx];
            if (slot.psl == kEmptyPsl)
            {
                return false; // Not found
            }
            if (slot.psl < psl)
            {
                return false; // Robin Hood early termination
            }
            if (slot.hash == hash && EqualTo<K>{}(slot.key, key))
            {
                // Found — destroy and backward-shift
                slot.key.~K();
                slot.value.~V();
                BackwardShift(idx);
                --m_size;
                return true;
            }
            ++psl;
            idx = (idx + 1) & (m_capacity - 1);
        }
    }

    /// @brief Removes all entries. Does not release storage.
    void Clear()
    {
        DestroyAllSlots();
        // Mark all slots empty
        for (usize i = 0; i < m_capacity; ++i)
        {
            m_slots[i].psl = kEmptyPsl;
        }
        m_size = 0;
    }

    // ── Iteration ───────────────────────────────────────────────────────────

    /// @brief Iterates over all key-value pairs and invokes the callback.
    /// @tparam Fn Callable with signature void(const K& key, V& value).
    /// @param fn The callback function to invoke for each entry.
    template<typename Fn>
    void ForEach(Fn&& fn)
    {
        for (usize i = 0; i < m_capacity; ++i)
        {
            if (m_slots[i].psl != kEmptyPsl)
            {
                fn(m_slots[i].key, m_slots[i].value);
            }
        }
    }

    /// @brief Iterates over all key-value pairs (const) and invokes the callback.
    /// @tparam Fn Callable with signature void(const K& key, const V& value).
    /// @param fn The callback function to invoke for each entry.
    template<typename Fn>
    void ForEach(Fn&& fn) const
    {
        for (usize i = 0; i < m_capacity; ++i)
        {
            if (m_slots[i].psl != kEmptyPsl)
            {
                fn(m_slots[i].key, m_slots[i].value);
            }
        }
    }

    /// @brief Simple forward iterator over occupied HashMap entries.
    class Iterator
    {
    public:
        /// @brief Key-value entry reference returned by the iterator.
        struct Entry
        {
            const K& key;
            V&       value;
        };

        Iterator& operator++()
        {
            ++m_index;
            AdvanceToOccupied();
            return *this;
        }

        [[nodiscard]] Entry operator*() const
        {
            return Entry{m_map->m_slots[m_index].key, m_map->m_slots[m_index].value};
        }

        [[nodiscard]] bool operator!=(const Iterator& other) const
        {
            return m_index != other.m_index;
        }

    private:
        friend class HashMap;

        Iterator(HashMap* map, usize index)
            : m_map(map)
            , m_index(index)
        {
            if (m_index < m_map->m_capacity)
            {
                AdvanceToOccupied();
            }
        }

        void AdvanceToOccupied()
        {
            while (m_index < m_map->m_capacity && m_map->m_slots[m_index].psl == kEmptyPsl)
            {
                ++m_index;
            }
        }

        HashMap* m_map   = nullptr;
        usize    m_index = 0;
    };

    /// @brief Const forward iterator over occupied HashMap entries.
    class ConstIterator
    {
    public:
        struct Entry
        {
            const K& key;
            const V& value;
        };

        ConstIterator& operator++()
        {
            ++m_index;
            AdvanceToOccupied();
            return *this;
        }

        [[nodiscard]] Entry operator*() const
        {
            return Entry{m_map->m_slots[m_index].key, m_map->m_slots[m_index].value};
        }

        [[nodiscard]] bool operator!=(const ConstIterator& other) const
        {
            return m_index != other.m_index;
        }

    private:
        friend class HashMap;

        ConstIterator(const HashMap* map, usize index)
            : m_map(map)
            , m_index(index)
        {
            if (m_index < m_map->m_capacity)
            {
                AdvanceToOccupied();
            }
        }

        void AdvanceToOccupied()
        {
            while (m_index < m_map->m_capacity && m_map->m_slots[m_index].psl == kEmptyPsl)
            {
                ++m_index;
            }
        }

        const HashMap* m_map   = nullptr;
        usize          m_index = 0;
    };

    [[nodiscard]] Iterator begin() { return Iterator(this, 0); }
    [[nodiscard]] Iterator end() { return Iterator(this, m_capacity); }
    [[nodiscard]] ConstIterator begin() const { return ConstIterator(this, 0); }
    [[nodiscard]] ConstIterator end() const { return ConstIterator(this, m_capacity); }

private:
    // ── Internal Helpers ────────────────────────────────────────────────────

    /// @brief Finds the slot containing the given key.
    [[nodiscard]] Slot* FindSlot(const K& key)
    {
        if (m_capacity == 0)
        {
            return nullptr;
        }

        u64 hash = m_hasher(key);
        usize idx = hash & (m_capacity - 1);
        u32 psl = 0;

        while (true)
        {
            Slot& slot = m_slots[idx];
            if (slot.psl == kEmptyPsl)
            {
                return nullptr;
            }
            if (slot.psl < psl)
            {
                return nullptr; // Robin Hood: key would have been placed here or earlier
            }
            if (slot.hash == hash && EqualTo<K>{}(slot.key, key))
            {
                return &slot;
            }
            ++psl;
            idx = (idx + 1) & (m_capacity - 1);
        }
    }

    /// @brief Finds the slot containing the given key (const).
    [[nodiscard]] const Slot* FindSlot(const K& key) const
    {
        return const_cast<HashMap*>(this)->FindSlot(key);
    }

    /// @brief Inserts a key-value pair into the current slot array.
    /// @note Assumes sufficient capacity. Handles Robin Hood swapping.
    template<typename VRef>
    V* InsertInternal(const K& key, VRef&& value)
    {
        u64 hash = m_hasher(key);
        usize idx = hash & (m_capacity - 1);
        u32 psl = 0;

        K insertKey = key;
        V insertValue = static_cast<VRef&&>(value);
        u64 insertHash = hash;
        V* result = nullptr;

        while (true)
        {
            Slot& slot = m_slots[idx];

            // Empty slot — place here
            if (slot.psl == kEmptyPsl)
            {
                new (&slot.key) K(static_cast<K&&>(insertKey));
                new (&slot.value) V(static_cast<V&&>(insertValue));
                slot.hash = insertHash;
                slot.psl  = psl;
                ++m_size;
                return result ? result : &slot.value;
            }

            // Same key — update value
            if (slot.hash == insertHash && EqualTo<K>{}(slot.key, insertKey))
            {
                slot.value = static_cast<VRef&&>(value);
                return &slot.value;
            }

            // Robin Hood: if current slot's PSL is less than ours, displace it
            if (slot.psl < psl)
            {
                // Save result pointer before first swap
                if (!result)
                {
                    // The entry we're inserting will end up somewhere else,
                    // but we need the pointer to where the *given key* is placed.
                    // We'll fix this after the loop.
                }

                // Swap current entry with the entry being inserted
                K tmpKey   = static_cast<K&&>(slot.key);
                V tmpValue = static_cast<V&&>(slot.value);
                u64 tmpHash = slot.hash;
                u32 tmpPsl  = slot.psl;

                slot.key   = static_cast<K&&>(insertKey);
                slot.value = static_cast<V&&>(insertValue);
                slot.hash  = insertHash;
                slot.psl   = psl;

                if (!result)
                {
                    result = &slot.value;
                }

                insertKey   = static_cast<K&&>(tmpKey);
                insertValue = static_cast<V&&>(tmpValue);
                insertHash  = tmpHash;
                psl         = tmpPsl;
            }

            ++psl;
            idx = (idx + 1) & (m_capacity - 1);
        }
    }

    /// @brief Backward-shifts entries after a deletion to fill the gap.
    /// @param emptyIdx The index of the slot that was just emptied.
    void BackwardShift(usize emptyIdx)
    {
        usize idx = (emptyIdx + 1) & (m_capacity - 1);

        while (true)
        {
            Slot& slot = m_slots[idx];

            // Stop if empty or at ideal position (PSL == 0)
            if (slot.psl == kEmptyPsl || slot.psl == 0)
            {
                m_slots[emptyIdx].psl = kEmptyPsl;
                return;
            }

            // Move this entry back one position
            Slot& emptySlot = m_slots[emptyIdx];
            new (&emptySlot.key) K(static_cast<K&&>(slot.key));
            new (&emptySlot.value) V(static_cast<V&&>(slot.value));
            emptySlot.hash = slot.hash;
            emptySlot.psl  = slot.psl - 1;

            slot.key.~K();
            slot.value.~V();

            emptyIdx = idx;
            idx = (idx + 1) & (m_capacity - 1);
        }
    }

    /// @brief Ensures the load factor won't be exceeded after one more insertion.
    void EnsureLoadFactor()
    {
        if (m_capacity == 0)
        {
            AllocateAndInitSlots(kMinCapacity);
            return;
        }
        // Grow if (m_size + 1) * 4 > m_capacity * 3  (load > 75%)
        if ((m_size + 1) * kLoadFactorDen > m_capacity * kLoadFactorNum)
        {
            Rehash(m_capacity * 2);
        }
    }

    /// @brief Allocates slot array and initializes all slots as empty.
    void AllocateAndInitSlots(usize capacity)
    {
        GEN_ASSERT(IsPowerOfTwo(capacity), "HashMap capacity must be power of 2");

        void* mem = m_allocator->Allocate(sizeof(Slot) * capacity, alignof(Slot));
        GEN_ASSERT(mem != nullptr, "HashMap — slot allocation failed");
        m_slots    = static_cast<Slot*>(mem);
        m_capacity = capacity;

        for (usize i = 0; i < capacity; ++i)
        {
            m_slots[i].psl = kEmptyPsl;
        }
    }

    /// @brief Rehashes all entries into a new slot array of the given capacity.
    void Rehash(usize newCapacity)
    {
        GEN_ASSERT(IsPowerOfTwo(newCapacity), "HashMap capacity must be power of 2");

        Slot* oldSlots    = m_slots;
        usize oldCapacity = m_capacity;
        usize oldSize     = m_size;

        // Allocate new slots
        void* mem = m_allocator->Allocate(sizeof(Slot) * newCapacity, alignof(Slot));
        GEN_ASSERT(mem != nullptr, "HashMap::Rehash — allocation failed");
        m_slots    = static_cast<Slot*>(mem);
        m_capacity = newCapacity;
        m_size     = 0;

        for (usize i = 0; i < newCapacity; ++i)
        {
            m_slots[i].psl = kEmptyPsl;
        }

        // Re-insert all entries from old table
        if (oldSlots)
        {
            for (usize i = 0; i < oldCapacity; ++i)
            {
                if (oldSlots[i].psl != kEmptyPsl)
                {
                    InsertInternal(
                        static_cast<K&&>(oldSlots[i].key),
                        static_cast<V&&>(oldSlots[i].value));

                    oldSlots[i].key.~K();
                    oldSlots[i].value.~V();
                }
            }

            m_allocator->Deallocate(oldSlots);
        }

        // Sanity check: we should have re-inserted exactly the same number
        GEN_ASSERT(m_size == oldSize,
                   "HashMap::Rehash — element count mismatch after rehash");
    }

    /// @brief Destroys key/value in all occupied slots.
    void DestroyAllSlots()
    {
        if (!m_slots)
        {
            return;
        }
        for (usize i = 0; i < m_capacity; ++i)
        {
            if (m_slots[i].psl != kEmptyPsl)
            {
                m_slots[i].key.~K();
                m_slots[i].value.~V();
            }
        }
    }

    /// @brief Frees the slot array memory.
    void DeallocateSlots()
    {
        if (m_slots)
        {
            m_allocator->Deallocate(m_slots);
            m_slots    = nullptr;
            m_capacity = 0;
        }
    }

    Core::Memory::Allocator* m_allocator = nullptr;
    Slot*                    m_slots     = nullptr;
    usize                    m_capacity  = 0;
    usize                    m_size      = 0;
    [[no_unique_address]] HashFn m_hasher{};
};

} // namespace Genesis
