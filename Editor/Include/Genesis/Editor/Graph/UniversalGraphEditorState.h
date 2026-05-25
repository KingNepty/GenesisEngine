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

    Asset::AssetID pinDragSourcePinId = Asset::AssetID::Invalid();
    Vec2 pinDragCreationPosition = Vec2::Zero();

    bool isMarqueeSelecting = false;
    bool marqueeAdditive = false;
    bool marqueeToggle = false;
    ImVec2 marqueeStartScreen = ImVec2(0.0f, 0.0f);
    ImVec2 marqueeEndScreen = ImVec2(0.0f, 0.0f);

    bool pendingFrameSelection = false;
    bool pendingFrameAll = false;
    bool snapEnabled = false;
    bool showMinimap = true;
    bool dragNodeAltDisconnect = false;
    f32 snapStep = 16.0f;
};

} // namespace Genesis::Editor
