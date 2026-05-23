#pragma once

/// @file UniversalGraphEditorState.h
/// @brief Persistent state for the domain-agnostic node graph editor canvas.

#include <Genesis/Editor/Graph/GraphEditorState.h>
#include <Genesis/Asset/AssetID.h>
#include <Genesis/Core/Math/Vec2.h>

#include <imgui.h>

#include <cstddef>
#include <unordered_set>

namespace Genesis::Editor
{

struct UniversalGraphEditorState
{
    ImVec2 panOffset = ImVec2(0.0f, 0.0f);
    f32 zoom = 1.0f;

    std::unordered_set<Asset::AssetID, AssetIDHasher> selectedNodes{};

    Asset::AssetID hoveredNodeId = Asset::AssetID::Invalid();
    Asset::AssetID hoveredPinId = Asset::AssetID::Invalid();
    Asset::AssetID dragStartPinId = Asset::AssetID::Invalid();
    Asset::AssetID draggedNodeId = Asset::AssetID::Invalid();

    Vec2 contextMenuGraphPosition = Vec2::Zero();
};

} // namespace Genesis::Editor
