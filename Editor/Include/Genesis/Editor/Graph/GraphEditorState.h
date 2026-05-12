#pragma once

/// @file GraphEditorState.h
/// @brief Persistent state for the reusable node graph editor canvas.

#include <Genesis/Asset/AssetID.h>
#include <Genesis/Core/Math/Vec2.h>

#include <imgui.h>

#include <cstddef>
#include <unordered_set>

namespace Genesis::Editor
{

struct AssetIDHasher
{
    [[nodiscard]] usize operator()(Asset::AssetID value) const
    {
        const u64 mixed = value.high ^ (value.low + 0x9e3779b97f4a7c15ull + (value.high << 6u) + (value.high >> 2u));
        return static_cast<usize>(mixed);
    }
};

struct GraphEditorState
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
