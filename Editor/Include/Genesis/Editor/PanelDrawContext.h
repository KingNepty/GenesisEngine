#pragma once

/// @file PanelDrawContext.h
/// @brief Bundled dependencies passed to every editor panel's Draw() method.

namespace Genesis::ECS { class Registry; }
namespace Genesis::Asset { class AssetDatabase; }
namespace Genesis::Runtime { struct EngineContext; }

namespace Genesis::Editor
{

struct EditorState;
class UndoRedoSystem;

/// @brief Shared context passed to every panel's Draw() call.
///
/// Consolidates the most common panel dependencies so Draw() signatures
/// stay compact. Panels with exotic needs (ViewportPanel, AssetBrowserPanel)
/// accept additional specialized parameters alongside the context.
struct PanelDrawContext
{
    EditorState&              editorState;
    ECS::Registry*            registry = nullptr;
    Runtime::EngineContext&   engineContext;
    UndoRedoSystem&           undoRedo;
    const Asset::AssetDatabase* assetDatabase = nullptr;
    const char*               projectRoot = nullptr;
};

} // namespace Genesis::Editor
