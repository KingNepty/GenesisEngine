#pragma once

/// @file AssetHandle.h
/// @brief Type-safe generational handles for asset access.
/// @details AssetHandle<T> is an 8-byte identifier (index + generation)
///          used to reference assets without exposing raw pointers.

#include <Genesis/Core/Types.h>

namespace Genesis::Asset
{

/// @brief Untyped generational handle for asset slot addressing.
struct AssetHandleBase
{
    u32 index      = kInvalidIndex;
    u32 generation = 0;

    [[nodiscard]] bool IsValid() const
    {
        return index != kInvalidIndex;
    }

    [[nodiscard]] static constexpr AssetHandleBase Invalid()
    {
        return AssetHandleBase{kInvalidIndex, 0};
    }

    [[nodiscard]] bool operator==(AssetHandleBase other) const
    {
        return index == other.index && generation == other.generation;
    }

    [[nodiscard]] bool operator!=(AssetHandleBase other) const
    {
        return !(*this == other);
    }
};

/// @brief Type-safe generational asset handle.
/// @tparam T Asset payload/category type.
template<typename T>
struct AssetHandle
{
    u32 index      = kInvalidIndex;
    u32 generation = 0;

    [[nodiscard]] bool IsValid() const
    {
        return index != kInvalidIndex;
    }

    [[nodiscard]] static constexpr AssetHandle Invalid()
    {
        return AssetHandle{kInvalidIndex, 0};
    }

    [[nodiscard]] AssetHandleBase ToBase() const
    {
        return AssetHandleBase{index, generation};
    }

    [[nodiscard]] bool operator==(AssetHandle other) const
    {
        return index == other.index && generation == other.generation;
    }

    [[nodiscard]] bool operator!=(AssetHandle other) const
    {
        return !(*this == other);
    }
};

static_assert(sizeof(AssetHandleBase) == 8, "AssetHandleBase must be exactly 8 bytes");
static_assert(sizeof(AssetHandle<u8>) == 8, "AssetHandle<T> must be exactly 8 bytes");

} // namespace Genesis::Asset
