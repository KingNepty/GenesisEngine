#pragma once

/// @file NodeRegistry.h
/// @brief Flow Graph node registry for editor node palette and styling.
/// @details Provides node palette entries, category colors, and node style
///          resolution for the UniversalGraphEditor.

#include <Genesis/Editor/Graph/UniversalGraphEditor.h>
#include <Genesis/Scene/FlowScriptGraph.h>

#include <vector>

namespace Genesis::Editor
{

[[nodiscard]] ImU32 GetFlowNodeHeaderColor(Scene::FlowScriptNodeCategory category);

class FlowGraphNodeRegistry
{
public:
    FlowGraphNodeRegistry();

    [[nodiscard]] Span<const NodePaletteEntry> GetPalette() const;
    [[nodiscard]] std::vector<NodePaletteEntry> GetCompatiblePalette(Scene::GraphPinType sourceType,
                                                                     Scene::GraphPinDirection sourceDirection) const;
    [[nodiscard]] NodeStyle ResolveNodeStyle(const std::string& nodeTypeId) const;
    [[nodiscard]] static ImU32 ResolveCategoryColor(Scene::FlowScriptNodeCategory category);

private:
    std::vector<NodePaletteEntry> m_palette{};
};

} // namespace Genesis::Editor
