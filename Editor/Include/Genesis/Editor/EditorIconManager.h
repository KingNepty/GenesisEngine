#pragma once

/// @file EditorIconManager.h
/// @brief Editor-owned icon texture cache for ImGui usage.

#include <Genesis/Core/Types.h>

namespace Genesis::Render
{
class Renderer;
}

namespace Genesis::Editor
{

enum class EditorIconKind : u8
{
    Folder,
    File,
    Script,
    Mesh,
    Material,
    Scene,
    Texture,
    Animation,
    Animator,
    Audio,
    ToolbarSelection,
    ToolbarTerrain,
    ToolbarFoliage,
    Unknown,
};

class EditorIconManager
{
public:
    EditorIconManager() = default;
    ~EditorIconManager() = default;

    EditorIconManager(const EditorIconManager&) = delete;
    EditorIconManager& operator=(const EditorIconManager&) = delete;

    [[nodiscard]] bool Initialize(Render::Renderer& renderer, const char* projectRoot);
    void Shutdown();

    [[nodiscard]] bool IsInitialized() const { return m_initialized; }
    [[nodiscard]] void* GetIconTextureId(EditorIconKind kind) const;

private:
    struct IconHandle
    {
        void* textureId = nullptr;
        bool  valid = false;
    };

    [[nodiscard]] static bool LoadIconTexture(Render::Renderer& renderer,
                                              const char* absolutePath,
                                              IconHandle& outIcon);
    [[nodiscard]] static bool CreateFallbackIcon(Render::Renderer& renderer,
                                                 u8 red,
                                                 u8 green,
                                                 u8 blue,
                                                 IconHandle& outIcon);

    bool m_initialized = false;
    IconHandle m_folderIcon{};
    IconHandle m_fileIcon{};
    IconHandle m_scriptIcon{};
    IconHandle m_meshIcon{};
    IconHandle m_materialIcon{};
    IconHandle m_sceneIcon{};
    IconHandle m_textureIcon{};
    IconHandle m_animationIcon{};
    IconHandle m_animatorIcon{};
    IconHandle m_audioIcon{};
    IconHandle m_toolbarSelectionIcon{};
    IconHandle m_toolbarTerrainIcon{};
    IconHandle m_toolbarFoliageIcon{};
    IconHandle m_unknownIcon{};
};

} // namespace Genesis::Editor
