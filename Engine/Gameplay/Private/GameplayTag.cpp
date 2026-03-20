#include <Genesis/Gameplay/GameplayTag.h>

namespace Genesis::Gameplay
{

GameplayTag GameplayTagRegistry::RegisterTag(StringView path)
{
    const StringId tagId(path);
    if (!tagId.IsValid())
    {
        return GameplayTag{};
    }

    const u64 key = tagId.GetHash();
    if (m_parentByTag.find(key) == m_parentByTag.end())
    {
        const StringId parent = ComputeParentTag(path);
        m_parentByTag.emplace(key, parent.GetHash());
    }

    return GameplayTag{tagId};
}

bool GameplayTagRegistry::IsRegistered(GameplayTag tag) const
{
    if (!tag.IsValid())
    {
        return false;
    }
    return m_parentByTag.find(tag.id.GetHash()) != m_parentByTag.end();
}

bool GameplayTagRegistry::IsChildOf(GameplayTag child, GameplayTag parent, bool includeEqual) const
{
    if (!child.IsValid() || !parent.IsValid())
    {
        return false;
    }

    const u64 childHash = child.id.GetHash();
    const u64 parentHash = parent.id.GetHash();

    if (includeEqual && childHash == parentHash)
    {
        return true;
    }

    u64 current = childHash;
    for (;;)
    {
        const auto it = m_parentByTag.find(current);
        if (it == m_parentByTag.end())
        {
            return false;
        }

        const u64 parentOfCurrent = it->second;
        if (parentOfCurrent == 0)
        {
            return false;
        }
        if (parentOfCurrent == parentHash)
        {
            return true;
        }

        current = parentOfCurrent;
    }
}

StringId GameplayTagRegistry::ComputeParentTag(StringView path)
{
    if (path.IsEmpty())
    {
        return StringId{};
    }

    usize lastDot = StringView::kNpos;
    for (usize i = 0; i < path.Length(); ++i)
    {
        if (path[i] == '.')
        {
            lastDot = i;
        }
    }

    if (lastDot == StringView::kNpos || lastDot == 0)
    {
        return StringId{};
    }

    return StringId(path.Prefix(lastDot));
}

} // namespace Genesis::Gameplay
