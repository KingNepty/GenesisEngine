/// @file NodeRegistry.cpp
/// @brief Flow Graph node registry implementation.

#include <Genesis/Editor/VisualScript/NodeRegistry.h>

namespace Genesis::Editor
{

ImU32 FlowGraphNodeRegistry::ResolveCategoryColor(Scene::FlowScriptNodeCategory category)
{
    switch (category)
    {
        case Scene::FlowScriptNodeCategory::Event: return IM_COL32(231, 76, 60, 255);
        case Scene::FlowScriptNodeCategory::Flow: return IM_COL32(236, 240, 241, 255);
        case Scene::FlowScriptNodeCategory::Math: return IM_COL32(46, 204, 113, 255);
        case Scene::FlowScriptNodeCategory::Entity: return IM_COL32(52, 152, 219, 255);
        case Scene::FlowScriptNodeCategory::Variable: return IM_COL32(155, 89, 182, 255);
        case Scene::FlowScriptNodeCategory::Literal: return IM_COL32(241, 196, 15, 255);
        default: return IM_COL32(128, 128, 128, 255);
    }
}

FlowGraphNodeRegistry::FlowGraphNodeRegistry()
{
    m_palette.reserve(32);

    for (u32 i = 0; i <= static_cast<u32>(Scene::FlowScriptNodeType::LiteralString); ++i)
    {
        const Scene::FlowScriptNodeTypeInfo info = Scene::GetFlowScriptNodeTypeInfo(
            static_cast<Scene::FlowScriptNodeType>(i));

        NodePaletteEntry entry{};
        entry.typeId = info.typeId;
        entry.displayName = info.displayName;
        entry.category = Scene::FlowScriptNodeCategoryName(info.category);
        entry.categoryColor = ResolveCategoryColor(info.category);
        m_palette.push_back(static_cast<NodePaletteEntry&&>(entry));
    }
}

Span<const NodePaletteEntry> FlowGraphNodeRegistry::GetPalette() const
{
    return Span<const NodePaletteEntry>(m_palette.data(), m_palette.size());
}

NodeStyle FlowGraphNodeRegistry::ResolveNodeStyle(const std::string& nodeTypeId) const
{
    NodeStyle style{};
    style.bodyColor = IM_COL32(36, 45, 54, 235);

    for (const NodePaletteEntry& entry : m_palette)
    {
        if (entry.typeId == nodeTypeId)
        {
            style.titleColor = entry.categoryColor;
            return style;
        }
    }

    style.titleColor = IM_COL32(48, 88, 122, 255);
    return style;
}

} // namespace Genesis::Editor
