#include <Genesis/Gameplay/GameplayTag.h>
#include <Genesis/Gameplay/GameplayComponents.h>

#include <Genesis/Core/Assert.h>
#include <Genesis/ECS/Registry.h>

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace Genesis::Gameplay
{

namespace
{
[[nodiscard]] const std::string& GetInvalidTagName()
{
    static const std::string kInvalidTagName = "<None>";
    return kInvalidTagName;
}

[[nodiscard]] const std::string& GetUnknownTagName()
{
    static const std::string kUnknownTagName = "<UnknownTag>";
    return kUnknownTagName;
}
} // namespace

GameplayTagRegistry& GameplayTagRegistry::Get()
{
    static GameplayTagRegistry registry;
    return registry;
}

GameplayTag GameplayTagRegistry::Register(std::string_view name)
{
    const std::string normalized = NormalizeName(name);
    if (normalized.empty())
    {
        return GameplayTag{};
    }

    const auto existing = m_nameToId.find(normalized);
    if (existing != m_nameToId.end())
    {
        return GameplayTag{existing->second};
    }

    GEN_ASSERT(m_nextId != 0, "GameplayTagRegistry id counter overflowed");
    const u32 id = m_nextId++;

    const auto [it, inserted] = m_nameToId.emplace(normalized, id);
    GEN_ASSERT(inserted, "GameplayTagRegistry failed to insert tag name");
    (void)it;

    const auto [nameIt, nameInserted] = m_idToName.emplace(id, normalized);
    GEN_ASSERT(nameInserted, "GameplayTagRegistry failed to insert tag id");
    (void)nameIt;

    u32 parentId = 0;
    const usize lastDot = normalized.find_last_of('.');
    if (lastDot != std::string::npos && lastDot > 0)
    {
        parentId = Register(std::string_view(normalized.data(), lastDot)).id;
    }

    m_parentById[id] = parentId;
    return GameplayTag{id};
}

GameplayTag GameplayTagRegistry::Get(std::string_view name) const
{
    const std::string normalized = NormalizeName(name);
    const auto it = m_nameToId.find(normalized);
    GEN_ASSERT(it != m_nameToId.end(), "GameplayTagRegistry::Get missing tag name");
    if (it == m_nameToId.end())
    {
        return GameplayTag{};
    }

    return GameplayTag{it->second};
}

GameplayTag GameplayTagRegistry::Find(std::string_view name) const
{
    const std::string normalized = NormalizeName(name);
    const auto it = m_nameToId.find(normalized);
    if (it == m_nameToId.end())
    {
        return GameplayTag{};
    }

    return GameplayTag{it->second};
}

const std::string& GameplayTagRegistry::ToString(GameplayTag tag) const
{
    if (!tag.IsValid())
    {
        return GetInvalidTagName();
    }

    const auto it = m_idToName.find(tag.id);
    if (it != m_idToName.end())
    {
        return it->second;
    }

    return GetUnknownTagName();
}

void GameplayTagRegistry::InitializeDefaults()
{
    if (m_defaultsInitialized)
    {
        return;
    }

    m_defaultsInitialized = true;
    static_cast<void>(Register("Character.Player"));
}

bool GameplayTagRegistry::IsRegistered(GameplayTag tag) const
{
    if (!tag.IsValid())
    {
        return false;
    }
    return m_idToName.find(tag.id) != m_idToName.end();
}

bool GameplayTagRegistry::IsChildOf(GameplayTag child, GameplayTag parent, bool includeEqual) const
{
    if (!child.IsValid() || !parent.IsValid())
    {
        return false;
    }

    const u32 childId = child.id;
    const u32 parentId = parent.id;

    if (includeEqual && childId == parentId)
    {
        return true;
    }

    u32 current = childId;
    for (;;)
    {
        const auto it = m_parentById.find(current);
        if (it == m_parentById.end())
        {
            return false;
        }

        const u32 parentOfCurrent = it->second;
        if (parentOfCurrent == 0)
        {
            return false;
        }
        if (parentOfCurrent == parentId)
        {
            return true;
        }

        current = parentOfCurrent;
    }
}

GameplayTag GameplayTagRegistry::RegisterLegacyHash(u64 legacyHash)
{
    if (legacyHash == 0)
    {
        return GameplayTag{};
    }

    const auto existing = m_legacyHashToId.find(legacyHash);
    if (existing != m_legacyHashToId.end())
    {
        return GameplayTag{existing->second};
    }

    char fallbackName[40] = {};
    std::snprintf(
        fallbackName,
        sizeof(fallbackName),
        "Legacy.%016llX",
        static_cast<unsigned long long>(legacyHash));
    const GameplayTag tag = Register(fallbackName);
    m_legacyHashToId.emplace(legacyHash, tag.id);
    return tag;
}

std::string GameplayTagRegistry::NormalizeName(std::string_view name)
{
    usize start = 0;
    usize end = name.size();

    while (start < end && std::isspace(static_cast<unsigned char>(name[start])) != 0)
    {
        ++start;
    }

    while (end > start && std::isspace(static_cast<unsigned char>(name[end - 1])) != 0)
    {
        --end;
    }

    return std::string(name.substr(start, end - start));
}

bool HasTag(const ECS::Registry& registry,
            ECS::Entity entity,
            GameplayTag tag,
            bool includeParents)
{
    const auto* tagSet = registry.TryGetComponent<GameplayTagSetComponent>(entity);
    if (tagSet == nullptr)
    {
        return false;
    }

    return tagSet->HasTag(GameplayTagRegistry::Get(), tag, includeParents);
}

bool HasTag(const ECS::Registry& registry,
            ECS::Entity entity,
            std::string_view name,
            bool includeParents)
{
    const GameplayTag tag = GameplayTagRegistry::Get().Get(name);
    return HasTag(registry, entity, tag, includeParents);
}

bool AddTag(ECS::Registry& registry, ECS::Entity entity, GameplayTag tag)
{
    if (!tag.IsValid())
    {
        return false;
    }

    GameplayTagSetComponent* tagSet = registry.TryGetComponent<GameplayTagSetComponent>(entity);
    if (tagSet == nullptr)
    {
        tagSet = &registry.AddComponent<GameplayTagSetComponent>(entity);
    }

    return tagSet->AddTag(tag);
}

bool AddTag(ECS::Registry& registry, ECS::Entity entity, std::string_view name)
{
    return AddTag(registry, entity, GameplayTagRegistry::Get().Register(name));
}

bool RemoveTag(ECS::Registry& registry, ECS::Entity entity, GameplayTag tag)
{
    GameplayTagSetComponent* tagSet = registry.TryGetComponent<GameplayTagSetComponent>(entity);
    if (tagSet == nullptr)
    {
        return false;
    }

    return tagSet->RemoveTag(tag);
}

bool RemoveTag(ECS::Registry& registry, ECS::Entity entity, std::string_view name)
{
    return RemoveTag(registry, entity, GameplayTagRegistry::Get().Get(name));
}

} // namespace Genesis::Gameplay
