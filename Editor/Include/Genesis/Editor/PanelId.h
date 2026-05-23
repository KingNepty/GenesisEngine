#pragma once

/// @file PanelId.h
/// @brief Centralised per-panel identity for visibility, menu toggles, and future registration.

#include <Genesis/Core/Types.h>

namespace Genesis::Editor
{

/// @brief Enumerates every editor panel.
///
/// Used to index visibility arrays, Window menu toggles, and eventually
/// a polymorphic panel registry. Count always equals the number of valid IDs.
enum class PanelId : u8
{
    Hierarchy,
    Inspector,
    Viewport,
    Console,
    AssetBrowser,
    MaterialEditor,
    AnimationSystem,       // composite: AnimationGraph + embeddable BlendTree
    RenderSettings,
    PostProcessSettings,
    ImportSettings,
    Profiler,
    Terrain,
    Foliage,
    FlowGraph,
    Preferences,

    Count
};

} // namespace Genesis::Editor
