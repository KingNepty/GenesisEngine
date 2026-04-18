#pragma once

/// @file GameplayTag.h
/// @brief Compact gameplay tag + registry with hierarchical parent matching.

#include <Genesis/Core/Types.h>
#include <Genesis/ECS/Entity.h>

#include <string>
#include <string_view>
#include <unordered_map>

namespace Genesis::ECS
{
class Registry;
}

namespace Genesis::Gameplay
{

struct GameplayTag
{
    u32 id = 0;

    [[nodiscard]] bool IsValid() const { return id != 0; }
    [[nodiscard]] bool operator==(GameplayTag other) const { return id == other.id; }
    [[nodiscard]] bool operator!=(GameplayTag other) const { return id != other.id; }
};

class GameplayTagRegistry
{
public:
    [[nodiscard]] static GameplayTagRegistry& Get();

    GameplayTagRegistry() = default;

    [[nodiscard]] GameplayTag Register(std::string_view name);
    [[nodiscard]] GameplayTag Get(std::string_view name) const;
    [[nodiscard]] GameplayTag Find(std::string_view name) const;
    [[nodiscard]] const std::string& ToString(GameplayTag tag) const;
    void InitializeDefaults();

    // Backward-compat support for legacy scene files that persisted hash-only tag values.
    [[nodiscard]] GameplayTag RegisterLegacyHash(u64 legacyHash);

    [[nodiscard]] const std::unordered_map<u32, std::string>& GetIdToNameMap() const { return m_idToName; }
    [[nodiscard]] bool IsRegistered(GameplayTag tag) const;
    [[nodiscard]] bool IsChildOf(GameplayTag child, GameplayTag parent, bool includeEqual = true) const;

private:
    [[nodiscard]] static std::string NormalizeName(std::string_view name);

    std::unordered_map<std::string, u32> m_nameToId{};
    std::unordered_map<u32, std::string> m_idToName{};
    std::unordered_map<u32, u32> m_parentById{};
    std::unordered_map<u64, u32> m_legacyHashToId{};
    u32 m_nextId = 1;
    bool m_defaultsInitialized = false;
};

[[nodiscard]] bool HasTag(const ECS::Registry& registry,
                         ECS::Entity entity,
                         GameplayTag tag,
                         bool includeParents = true);

[[nodiscard]] bool HasTag(const ECS::Registry& registry,
                         ECS::Entity entity,
                         std::string_view name,
                         bool includeParents = true);

[[nodiscard]] bool AddTag(ECS::Registry& registry, ECS::Entity entity, GameplayTag tag);
[[nodiscard]] bool AddTag(ECS::Registry& registry, ECS::Entity entity, std::string_view name);

[[nodiscard]] bool RemoveTag(ECS::Registry& registry, ECS::Entity entity, GameplayTag tag);
[[nodiscard]] bool RemoveTag(ECS::Registry& registry, ECS::Entity entity, std::string_view name);

} // namespace Genesis::Gameplay
