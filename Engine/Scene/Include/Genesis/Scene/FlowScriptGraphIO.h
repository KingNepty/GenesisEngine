#pragma once

/// @file FlowScriptGraphIO.h
/// @brief Simple text serialization for Flow Graph (.gscript) files.

#include <Genesis/Scene/FlowScriptGraph.h>

namespace Genesis::Scene
{

/// @brief Saves a FlowScriptGraph to a .gscript text file.
/// @return true on success.
[[nodiscard]] bool SaveFlowScriptGraph(const FlowScriptGraph& graph, const char* filePath);

/// @brief Loads a FlowScriptGraph from a .gscript text file.
/// @return true on success.
[[nodiscard]] bool LoadFlowScriptGraph(FlowScriptGraph& outGraph, const char* filePath);

} // namespace Genesis::Scene
