#pragma once

/// @file VisualScriptComponent.h
/// @brief ECS component that binds a Flow Graph to an entity.

#include <Genesis/Scene/FlowScriptGraph.h>
#include <Genesis/Asset/AssetID.h>

namespace Genesis::Scene
{

/// @brief ECS component for visual scripting via Flow Graphs.
/// @details Holds a reference to a .gscript asset plus the deserialized
///          graph data ready for runtime execution.
struct VisualScriptComponent
{
    Asset::AssetID scriptAssetId = Asset::AssetID::Invalid();
    char scriptAssetPath[512] = {};
    FlowScriptGraph graph{};
};

} // namespace Genesis::Scene
