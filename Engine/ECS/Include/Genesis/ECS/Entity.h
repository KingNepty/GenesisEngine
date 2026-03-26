#pragma once

/// @file Entity.h
/// @brief Generational entity index for the Genesis ECS.
/// @details An Entity is a lightweight 64-bit identifier composed of a 32-bit
///          index and a 32-bit generation counter. The generation counter is
///          incremented each time an index is recycled, preventing use-after-destroy
///          bugs. Entity indices are recycled through a free list inside the Registry.

#include <Genesis/Core/Types.h>

namespace Genesis::ECS
{

/// @brief Reserved generation value used for deferred CommandBuffer placeholders.
///
/// Live registry entities must never use this generation so deferred placeholders
/// can be distinguished from real entities during CommandBuffer playback.
constexpr u32 kDeferredEntityGeneration = 0xFFFFFFFFu;

/// @brief Lightweight entity identifier — 32-bit index + 32-bit generation.
///
/// Entities are generational indices into the Registry. The index identifies the
/// entity slot; the generation detects stale references after destruction. Two
/// entities compare equal only when both index AND generation match.
///
/// @note Entities are trivially copyable POD. No heap allocation. No virtual functions.
struct Entity
{
    u32 index      = kInvalidIndex; ///< Slot index in the entity array.
    u32 generation = 0;             ///< Generation counter for stale-reference detection.

    /// @brief Returns true if index and generation both match.
    [[nodiscard]] bool operator==(Entity other) const
    {
        return index == other.index && generation == other.generation;
    }

    /// @brief Returns true if index or generation differ.
    [[nodiscard]] bool operator!=(Entity other) const
    {
        return !(*this == other);
    }

    /// @brief Returns true if this entity has a valid (non-sentinel) index.
    [[nodiscard]] bool IsValid() const
    {
        return index != kInvalidIndex;
    }

    /// @brief Returns the canonical invalid entity sentinel.
    [[nodiscard]] static constexpr Entity Invalid()
    {
        return Entity{kInvalidIndex, 0};
    }
};

/// @brief Hash functor for Entity — allows use as HashMap key.
struct EntityHash
{
    [[nodiscard]] u64 operator()(Entity e) const
    {
        // Combine index and generation into a single 64-bit hash.
        u64 h = static_cast<u64>(e.index);
        h = (h ^ (static_cast<u64>(e.generation) << 32)) * 0x9E3779B97F4A7C15ULL;
        return h;
    }
};

static_assert(sizeof(Entity) == 8, "Entity must be exactly 8 bytes");

} // namespace Genesis::ECS
