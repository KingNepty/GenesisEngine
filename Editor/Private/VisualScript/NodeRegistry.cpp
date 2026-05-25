/// @file NodeRegistry.cpp
/// @brief Flow Graph node registry implementation.

#include <Genesis/Editor/VisualScript/NodeRegistry.h>

#include <algorithm>

namespace Genesis::Editor
{

namespace
{

[[nodiscard]] bool HasCompatiblePin(const Scene::FlowScriptNodeTypeInfo& info,
                                    Scene::GraphPinType sourceType,
                                    Scene::GraphPinDirection sourceDirection)
{
    const std::vector<Scene::FlowScriptNodePinDef>& pins =
        (sourceDirection == Scene::GraphPinDirection::Output) ? info.inputs : info.outputs;

    for (const Scene::FlowScriptNodePinDef& pin : pins)
    {
        if (pin.type == sourceType)
        {
            return true;
        }
    }

    return false;
}

} // namespace

ImU32 GetFlowNodeHeaderColor(Scene::FlowScriptNodeCategory category)
{
    switch (category)
    {
        case Scene::FlowScriptNodeCategory::Event: return IM_COL32(166, 54, 58, 255);
        case Scene::FlowScriptNodeCategory::Flow: return IM_COL32(55, 66, 78, 255);
        case Scene::FlowScriptNodeCategory::Math: return IM_COL32(69, 132, 72, 255);
        case Scene::FlowScriptNodeCategory::Entity: return IM_COL32(45, 104, 154, 255);
        case Scene::FlowScriptNodeCategory::Variable: return IM_COL32(103, 67, 150, 255);
        case Scene::FlowScriptNodeCategory::Literal: return IM_COL32(171, 126, 39, 255);
        case Scene::FlowScriptNodeCategory::Animator: return IM_COL32(65, 126, 78, 255);
        case Scene::FlowScriptNodeCategory::Input: return IM_COL32(43, 108, 128, 255);
        case Scene::FlowScriptNodeCategory::Character: return IM_COL32(153, 86, 50, 255);
        case Scene::FlowScriptNodeCategory::Time: return IM_COL32(60, 110, 138, 255);
        case Scene::FlowScriptNodeCategory::Debug: return IM_COL32(120, 84, 52, 255);
        default: return IM_COL32(74, 82, 92, 255);
    }
}

ImU32 FlowGraphNodeRegistry::ResolveCategoryColor(Scene::FlowScriptNodeCategory category)
{
    return GetFlowNodeHeaderColor(category);
}

FlowGraphNodeRegistry::FlowGraphNodeRegistry()
{
    m_palette.reserve(48);

    for (u32 i = 0; i < static_cast<u32>(Scene::FlowScriptNodeType::Count); ++i)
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

    std::sort(m_palette.begin(), m_palette.end(),
        [](const NodePaletteEntry& a, const NodePaletteEntry& b)
        {
            if (a.category != b.category) { return a.category < b.category; }
            return a.displayName < b.displayName;
        });
}

Span<const NodePaletteEntry> FlowGraphNodeRegistry::GetPalette() const
{
    return Span<const NodePaletteEntry>(m_palette.data(), m_palette.size());
}

std::vector<NodePaletteEntry> FlowGraphNodeRegistry::GetCompatiblePalette(Scene::GraphPinType sourceType,
                                                                          Scene::GraphPinDirection sourceDirection) const
{
    std::vector<NodePaletteEntry> compatible;
    compatible.reserve(m_palette.size());

    for (const NodePaletteEntry& entry : m_palette)
    {
        const Scene::FlowScriptNodeType nodeType = Scene::ParseFlowScriptNodeType(entry.typeId);
        const Scene::FlowScriptNodeTypeInfo info = Scene::GetFlowScriptNodeTypeInfo(nodeType);
        if (HasCompatiblePin(info, sourceType, sourceDirection))
        {
            compatible.push_back(entry);
        }
    }

    return compatible;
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
