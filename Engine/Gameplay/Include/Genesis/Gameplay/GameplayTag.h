#pragma once

/// @file GameplayTag.h
/// @brief Compact gameplay tag + registry with hierarchical parent matching.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/String/StringId.h>
#include <Genesis/Core/String/StringView.h>

#include <unordered_map>

namespace Genesis::Gameplay
{

struct GameplayTag
{
    StringId id{};

    [[nodiscard]] bool IsValid() const { return id.IsValid(); }
    [[nodiscard]] bool operator==(GameplayTag other) const { return id == other.id; }
    [[nodiscard]] bool operator!=(GameplayTag other) const { return id != other.id; }
};

class GameplayTagRegistry
{
public:
    GameplayTagRegistry() = default;

    [[nodiscard]] GameplayTag RegisterTag(StringView path);
    [[nodiscard]] bool IsRegistered(GameplayTag tag) const;
    [[nodiscard]] bool IsChildOf(GameplayTag child, GameplayTag parent, bool includeEqual = true) const;

private:
    [[nodiscard]] static StringId ComputeParentTag(StringView path);

    std::unordered_map<u64, u64> m_parentByTag{};
};

} // namespace Genesis::Gameplay
