/// @file EditorIconManager.cpp
/// @brief Editor-owned icon texture cache for ImGui usage.

#include <Genesis/Editor/EditorIconManager.h>

#include <Genesis/Renderer/Renderer.h>
#include <Genesis/Core/Containers/Span.h>
#include <Genesis/Core/Log/Log.h>

#include <stb_image.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <vector>

namespace Genesis::Editor
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Editor;

[[nodiscard]] bool BuildIconAbsolutePath(const char* projectRoot,
                                         const char* fileName,
                                         char* outPath,
                                         usize outPathSize)
{
    if (projectRoot == nullptr || projectRoot[0] == '\0' ||
        fileName == nullptr || fileName[0] == '\0' ||
        outPath == nullptr || outPathSize == 0)
    {
        return false;
    }

    std::snprintf(outPath, outPathSize, "%s/assets/icons/%s", projectRoot, fileName);
    for (char* p = outPath; *p != '\0'; ++p)
    {
        if (*p == '\\')
        {
            *p = '/';
        }
    }
    return true;
}

} // namespace

bool EditorIconManager::Initialize(Render::Renderer& renderer, const char* projectRoot)
{
    if (m_initialized)
    {
        return true;
    }

    auto tryLoadAny = [&](std::initializer_list<const char*> candidates, IconHandle& outIcon) -> bool
    {
        char iconPath[1024] = {};
        for (const char* candidateName : candidates)
        {
            if (!BuildIconAbsolutePath(projectRoot, candidateName, iconPath, sizeof(iconPath)))
            {
                continue;
            }

            if (LoadIconTexture(renderer, iconPath, outIcon))
            {
                return true;
            }
        }

        return false;
    };

    bool allLoaded = true;

    if (!tryLoadAny({"folder.png", "Folder.png", "spawnPoint.png"}, m_folderIcon))
    {
        allLoaded = CreateFallbackIcon(renderer, 214, 170, 82, m_folderIcon) && allLoaded;
    }
    if (!tryLoadAny({"file.png", "File.png"}, m_fileIcon))
    {
        allLoaded = CreateFallbackIcon(renderer, 148, 148, 148, m_fileIcon) && allLoaded;
    }
    if (!tryLoadAny({"script.png", "Script.png"}, m_scriptIcon))
    {
        allLoaded = CreateFallbackIcon(renderer, 110, 170, 230, m_scriptIcon) && allLoaded;
    }
    if (!tryLoadAny({"mesh.png", "Mesh.png", "particle.png"}, m_meshIcon))
    {
        allLoaded = CreateFallbackIcon(renderer, 96, 162, 224, m_meshIcon) && allLoaded;
    }
    if (!tryLoadAny({"material.png", "Material.png", "light.png"}, m_materialIcon))
    {
        allLoaded = CreateFallbackIcon(renderer, 214, 146, 86, m_materialIcon) && allLoaded;
    }

    if (!tryLoadAny({"scene.png", "Scene.png", "file.png", "File.png"}, m_sceneIcon))
    {
        m_sceneIcon = m_fileIcon;
    }

    if (!tryLoadAny({"texture.png", "Texture.png", "file.png", "File.png"}, m_textureIcon))
    {
        allLoaded = CreateFallbackIcon(renderer, 108, 186, 108, m_textureIcon) && allLoaded;
    }
    if (!tryLoadAny({"animation.png", "Animation.png", "animations.png", "Animations.png", "file.png", "File.png"}, m_animationIcon))
    {
        allLoaded = CreateFallbackIcon(renderer, 255, 150, 120, m_animationIcon) && allLoaded;
    }
    if (!tryLoadAny({"animator.png", "Animator.png", "file.png", "File.png"}, m_animatorIcon))
    {
        allLoaded = CreateFallbackIcon(renderer, 202, 166, 88, m_animatorIcon) && allLoaded;
    }
    if (!tryLoadAny({"audioAsset.png", "AudioAsset.png", "audio.png", "Audio.png"}, m_audioIcon))
    {
        allLoaded = CreateFallbackIcon(renderer, 176, 126, 214, m_audioIcon) && allLoaded;
    }
    if (!tryLoadAny({"SelectionTool.png", "selectionTool.png", "selectiontool.png"}, m_toolbarSelectionIcon))
    {
        allLoaded = CreateFallbackIcon(renderer, 96, 162, 224, m_toolbarSelectionIcon) && allLoaded;
    }
    if (!tryLoadAny({"terrainTool.png", "TerrainTool.png", "terraintool.png"}, m_toolbarTerrainIcon))
    {
        allLoaded = CreateFallbackIcon(renderer, 108, 186, 108, m_toolbarTerrainIcon) && allLoaded;
    }
    if (!tryLoadAny({"FoliageTool.png", "foliageTool.png", "foliagetool.png"}, m_toolbarFoliageIcon))
    {
        allLoaded = CreateFallbackIcon(renderer, 124, 182, 96, m_toolbarFoliageIcon) && allLoaded;
    }

    if (!CreateFallbackIcon(renderer, 132, 132, 132, m_unknownIcon))
    {
        allLoaded = false;
    }

    m_initialized = true;
    if (!allLoaded)
    {
        GEN_LOG_WARN(kLogCategory, "[EditorIconManager] One or more icon textures failed to initialize");
    }

    return m_initialized;
}

void EditorIconManager::Shutdown()
{
    m_folderIcon = {};
    m_fileIcon = {};
    m_scriptIcon = {};
    m_meshIcon = {};
    m_materialIcon = {};
    m_sceneIcon = {};
    m_textureIcon = {};
    m_animationIcon = {};
    m_animatorIcon = {};
    m_audioIcon = {};
    m_toolbarSelectionIcon = {};
    m_toolbarTerrainIcon = {};
    m_toolbarFoliageIcon = {};
    m_unknownIcon = {};
    m_initialized = false;
}

void* EditorIconManager::GetIconTextureId(EditorIconKind kind) const
{
    const IconHandle* handle = nullptr;
    switch (kind)
    {
        case EditorIconKind::Folder:   handle = &m_folderIcon; break;
        case EditorIconKind::File:     handle = &m_fileIcon; break;
        case EditorIconKind::Script:   handle = &m_scriptIcon; break;
        case EditorIconKind::Mesh:     handle = &m_meshIcon; break;
        case EditorIconKind::Material: handle = &m_materialIcon; break;
        case EditorIconKind::Scene:    handle = &m_sceneIcon; break;
        case EditorIconKind::Texture:  handle = &m_textureIcon; break;
        case EditorIconKind::Animation:handle = &m_animationIcon; break;
        case EditorIconKind::Animator: handle = &m_animatorIcon; break;
        case EditorIconKind::Audio:    handle = &m_audioIcon; break;
        case EditorIconKind::ToolbarSelection: handle = &m_toolbarSelectionIcon; break;
        case EditorIconKind::ToolbarTerrain:   handle = &m_toolbarTerrainIcon; break;
        case EditorIconKind::ToolbarFoliage:   handle = &m_toolbarFoliageIcon; break;
        case EditorIconKind::Unknown:  handle = &m_unknownIcon; break;
        default:                       handle = &m_unknownIcon; break;
    }

    if (handle == nullptr || !handle->valid)
    {
        return nullptr;
    }

    return handle->textureId;
}

bool EditorIconManager::LoadIconTexture(Render::Renderer& renderer,
                                        const char* absolutePath,
                                        IconHandle& outIcon)
{
    outIcon = {};

    if (absolutePath == nullptr || absolutePath[0] == '\0')
    {
        return false;
    }

    if (!std::filesystem::exists(std::filesystem::path(absolutePath)))
    {
        return false;
    }

    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc* pixels = stbi_load(absolutePath, &width, &height, &channels, 4);
    if (pixels == nullptr || width <= 0 || height <= 0)
    {
        if (pixels != nullptr)
        {
            stbi_image_free(pixels);
        }
        return false;
    }

    const usize pixelBytes = static_cast<usize>(width) * static_cast<usize>(height) * 4u;
    u32 textureSlot = 0;
    void* textureId = nullptr;
    const bool uploaded = renderer.RegisterRuntimeTextureRgba8ImGui(
        Span<const u8>(reinterpret_cast<const u8*>(pixels), pixelBytes),
        static_cast<u32>(width),
        static_cast<u32>(height),
        textureSlot,
        textureId,
        false);

    stbi_image_free(pixels);

    if (!uploaded || textureId == nullptr)
    {
        return false;
    }

    outIcon.textureId = textureId;
    outIcon.valid = true;
    return true;
}

bool EditorIconManager::CreateFallbackIcon(Render::Renderer& renderer,
                                           u8 red,
                                           u8 green,
                                           u8 blue,
                                           IconHandle& outIcon)
{
    outIcon = {};

    static constexpr u32 kIconSize = 64;
    std::vector<u8> pixels;
    pixels.resize(static_cast<usize>(kIconSize) * static_cast<usize>(kIconSize) * 4u);

    for (u32 y = 0; y < kIconSize; ++y)
    {
        for (u32 x = 0; x < kIconSize; ++x)
        {
            const usize pixelOffset = (static_cast<usize>(y) * static_cast<usize>(kIconSize) + static_cast<usize>(x)) * 4u;
            const bool border = (x < 3u) || (y < 3u) || (x >= (kIconSize - 3u)) || (y >= (kIconSize - 3u));
            const bool diagonal = (x == y) || (x + y == (kIconSize - 1u));

            u8 shade = border ? 230u : 188u;
            if (diagonal)
            {
                shade = static_cast<u8>(std::min<u32>(255u, static_cast<u32>(shade) + 20u));
            }

            pixels[pixelOffset + 0u] = static_cast<u8>((static_cast<u32>(red) * static_cast<u32>(shade)) / 255u);
            pixels[pixelOffset + 1u] = static_cast<u8>((static_cast<u32>(green) * static_cast<u32>(shade)) / 255u);
            pixels[pixelOffset + 2u] = static_cast<u8>((static_cast<u32>(blue) * static_cast<u32>(shade)) / 255u);
            pixels[pixelOffset + 3u] = 255u;
        }
    }

    u32 textureSlot = 0;
    void* textureId = nullptr;
    if (!renderer.RegisterRuntimeTextureRgba8ImGui(
            Span<const u8>(pixels.data(), pixels.size()),
            kIconSize,
            kIconSize,
            textureSlot,
            textureId,
            false))
    {
        return false;
    }

    outIcon.textureId = textureId;
    outIcon.valid = (textureId != nullptr);
    return outIcon.valid;
}

} // namespace Genesis::Editor
