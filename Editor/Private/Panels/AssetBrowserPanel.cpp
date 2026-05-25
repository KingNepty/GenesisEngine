/// @file AssetBrowserPanel.cpp
/// @brief Implementation of the ImGui asset browser panel.
/// @details Provides directory navigation, file listing with type icons,
///          drag-drop source for .gena assets, search filtering, and
///          context menu actions (reimport, refresh, etc.).

#include <Genesis/Editor/Panels/AssetBrowserPanel.h>
#include <Genesis/Editor/AssetDragDropPayload.h>
#include <Genesis/Editor/FontAwesomeIcons.h>
#include <Genesis/Editor/EditorState.h>
#include <Genesis/Runtime/EngineContext.h>
#include <Genesis/Asset/AssetDatabase.h>
#include <Genesis/Asset/AssetImporter.h>
#include <Genesis/Asset/AssetRegistry.h>
#include <Genesis/Renderer/Renderer.h>
#include <Genesis/Platform/FileWatcher.h>
#include <Genesis/Platform/FileSystem.h>
#include <Genesis/Core/Containers/Span.h>
#include <Genesis/Core/Log/Log.h>
#include <Genesis/Scene/AnimatorSource.h>
#include <Genesis/Scene/SkeletalAnimationComponent.h>
#include <Genesis/Scene/FlowScriptGraphIO.h>

#include <imgui.h>
#include <stb_image.h>

#include <cstring>
#include <cstdio>
#include <string>
#include <filesystem>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <commdlg.h>
#undef CreateDirectory
#undef DeleteFile
#undef CopyFile
#endif

namespace Genesis::Editor
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Editor;

[[nodiscard]] char ToLowerAscii(char c)
{
    if (c >= 'A' && c <= 'Z')
    {
        return static_cast<char>(c + 32);
    }
    return c;
}

[[nodiscard]] bool EqualsIgnoreCase(const char* a, const char* b)
{
    if (a == nullptr || b == nullptr)
    {
        return false;
    }

    while (*a != '\0' && *b != '\0')
    {
        if (ToLowerAscii(*a) != ToLowerAscii(*b))
        {
            return false;
        }
        ++a;
        ++b;
    }

    return (*a == '\0' && *b == '\0');
}

[[nodiscard]] bool ContainsIgnoreCase(const char* text, const char* needle)
{
    if (text == nullptr || needle == nullptr)
    {
        return false;
    }

    const usize textLen = std::strlen(text);
    const usize needleLen = std::strlen(needle);
    if (needleLen == 0 || needleLen > textLen)
    {
        return false;
    }

    for (usize i = 0; i <= textLen - needleLen; ++i)
    {
        bool match = true;
        for (usize j = 0; j < needleLen; ++j)
        {
            if (ToLowerAscii(text[i + j]) != ToLowerAscii(needle[j]))
            {
                match = false;
                break;
            }
        }
        if (match)
        {
            return true;
        }
    }

    return false;
}

[[nodiscard]] bool MatchesFilter(const char* name, const char* filter)
{
    if (filter[0] == '\0')
    {
        return true;
    }

    const usize nameLen   = std::strlen(name);
    const usize filterLen = std::strlen(filter);
    if (filterLen > nameLen)
    {
        return false;
    }

    for (usize i = 0; i <= nameLen - filterLen; ++i)
    {
        bool match = true;
        for (usize j = 0; j < filterLen; ++j)
        {
            char a = name[i + j];
            char b = filter[j];
            if (a >= 'A' && a <= 'Z') { a = static_cast<char>(a + 32); }
            if (b >= 'A' && b <= 'Z') { b = static_cast<char>(b + 32); }
            if (a != b)
            {
                match = false;
                break;
            }
        }
        if (match)
        {
            return true;
        }
    }

    return false;
}

[[nodiscard]] bool IsSourceAssetExtension(const char* ext)
{
    return std::strcmp(ext, ".png")  == 0 ||
           std::strcmp(ext, ".jpg")  == 0 ||
           std::strcmp(ext, ".jpeg") == 0 ||
           std::strcmp(ext, ".tga")  == 0 ||
           std::strcmp(ext, ".bmp")  == 0 ||
           std::strcmp(ext, ".gmat") == 0 ||
           std::strcmp(ext, ".ganimator") == 0 ||
           std::strcmp(ext, ".gltf") == 0 ||
           std::strcmp(ext, ".glb")  == 0 ||
           std::strcmp(ext, ".fbx")  == 0 ||
           std::strcmp(ext, ".obj")  == 0 ||
           std::strcmp(ext, ".dae")  == 0 ||
           std::strcmp(ext, ".3ds")  == 0 ||
           std::strcmp(ext, ".ply")  == 0 ||
           std::strcmp(ext, ".stl")  == 0 ||
           std::strcmp(ext, ".x")    == 0 ||
           std::strcmp(ext, ".blend") == 0 ||
           std::strcmp(ext, ".gfab") == 0 ||
           std::strcmp(ext, ".gscript") == 0 ||
           std::strcmp(ext, ".lua")  == 0;
}


[[nodiscard]] bool IsPrefabExtension(const char* ext)
{
    return ext != nullptr && EqualsIgnoreCase(ext, ".gfab");
}

[[nodiscard]] std::filesystem::path BuildUniqueDuplicatePath(const std::filesystem::path& sourcePath)
{
    const std::filesystem::path directory = sourcePath.parent_path();
    const std::string stem = sourcePath.stem().string();
    const std::string extension = sourcePath.extension().string();

    std::filesystem::path candidate = directory / (stem + "_Copy" + extension);
    std::error_code ec;
    if (!std::filesystem::exists(candidate, ec))
    {
        return candidate;
    }

    for (u32 i = 1; i < 1000; ++i)
    {
        char suffix[32] = {};
        std::snprintf(suffix, sizeof(suffix), "_Copy_%03u", i);
        candidate = directory / (stem + suffix + extension);
        ec.clear();
        if (!std::filesystem::exists(candidate, ec))
        {
            return candidate;
        }
    }

    return std::filesystem::path();
}

[[nodiscard]] bool DuplicateFileOnDisk(const char* sourcePath,
                                       std::filesystem::path& outDuplicatedPath)
{
    outDuplicatedPath = std::filesystem::path();

    if (sourcePath == nullptr || sourcePath[0] == '\0')
    {
        return false;
    }

    const std::filesystem::path source(sourcePath);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(source, ec) || ec)
    {
        return false;
    }

    const std::filesystem::path destination = BuildUniqueDuplicatePath(source);
    if (destination.empty())
    {
        return false;
    }

    ec.clear();
    std::filesystem::copy_file(source, destination, std::filesystem::copy_options::none, ec);
    if (ec)
    {
        return false;
    }

    outDuplicatedPath = destination;
    return true;
}

[[nodiscard]] std::filesystem::path BuildRuntimeAbsolutePath(const char* assetRoot,
                                                             const char* runtimePath)
{
    if (assetRoot == nullptr || assetRoot[0] == '\0' || runtimePath == nullptr || runtimePath[0] == '\0')
    {
        return std::filesystem::path();
    }

    const std::filesystem::path runtime(runtimePath);
    if (runtime.is_absolute())
    {
        return runtime;
    }

    const std::filesystem::path projectRoot = std::filesystem::path(assetRoot).parent_path();
    if (projectRoot.empty())
    {
        return std::filesystem::path();
    }

    return projectRoot / runtime;
}

[[nodiscard]] bool DeleteAssetBrowserEntryOnDisk(const AssetBrowserEntry& entry,
                                                 const char* assetRoot)
{
    if (entry.relativePath[0] == '\0')
    {
        return false;
    }

    const std::filesystem::path sourcePath(entry.relativePath);
    std::error_code ec;

    if (entry.isDirectory)
    {
        const auto removedCount = std::filesystem::remove_all(sourcePath, ec);
        if (ec)
        {
            GEN_LOG_WARN(kLogCategory,
                         "[AssetBrowser] Delete failed for directory '%s'",
                         entry.relativePath);
            return false;
        }
        return removedCount > 0;
    }

    const bool removedSource = std::filesystem::remove(sourcePath, ec);
    if (ec)
    {
        GEN_LOG_WARN(kLogCategory,
                     "[AssetBrowser] Delete failed for file '%s'",
                     entry.relativePath);
        return false;
    }

    // Clean up importer sidecar/runtime artifacts when descriptor data is available.
    std::filesystem::path sidecarPath(sourcePath);
    sidecarPath += ".genasset";
    ec.clear();
    std::filesystem::remove(sidecarPath, ec);

    const std::filesystem::path runtimeAbsolute = BuildRuntimeAbsolutePath(assetRoot, entry.runtimePath);
    if (!runtimeAbsolute.empty())
    {
        ec.clear();
        std::filesystem::remove(runtimeAbsolute, ec);
    }

    return removedSource;
}

[[nodiscard]] bool IsPathPrefix(const char* path, const char* prefix);

void NormalizePathSlashes(char* path)
{
    if (path == nullptr)
    {
        return;
    }

    for (char* c = path; *c != '\0'; ++c)
    {
        if (*c == '\\')
        {
            *c = '/';
        }
    }
}

[[nodiscard]] bool IsGmatSourceEntry(const AssetBrowserEntry& entry)
{
    return entry.isSourceAsset && EqualsIgnoreCase(entry.extension, ".gmat");
}

[[nodiscard]] bool IsSceneSourceEntry(const AssetBrowserEntry& entry)
{
    return !entry.isDirectory &&
           (entry.assetType == Asset::GenaAssetType::Scene ||
            EqualsIgnoreCase(entry.extension, ".gscene") ||
            EqualsIgnoreCase(entry.extension, ".genscene"));
}

[[nodiscard]] bool IsAnimatorSourceEntry(const AssetBrowserEntry& entry)
{
    return !entry.isDirectory
        && entry.isSourceAsset
        && (entry.assetType == Asset::GenaAssetType::Animator
            || EqualsIgnoreCase(entry.extension, ".ganimator"));
}

[[nodiscard]] bool IsFlowGraphSourceEntry(const AssetBrowserEntry& entry)
{
    return !entry.isDirectory
        && entry.isSourceAsset
        && EqualsIgnoreCase(entry.extension, ".gscript");
}

void ShowPathInExplorer(const char* path)
{
#ifdef _WIN32
    if (path == nullptr || path[0] == '\0')
    {
        return;
    }

    std::error_code ec;
    std::filesystem::path explorerPath = std::filesystem::absolute(std::filesystem::path(path), ec);
    if (ec)
    {
        explorerPath = std::filesystem::path(path);
    }

    explorerPath = explorerPath.lexically_normal();
    explorerPath.make_preferred();

    std::string explorerPathStr = explorerPath.string();
    if (explorerPathStr.empty())
    {
        return;
    }

    for (char& c : explorerPathStr)
    {
        if (c == '/')
        {
            c = '\\';
        }
    }

    std::string command = "explorer /select,\"" + explorerPathStr + "\"";
    static_cast<void>(::system(command.c_str()));
#else
    (void)path;
#endif
}

[[nodiscard]] bool IsInternalArtifactExtension(const char* ext)
{
    return EqualsIgnoreCase(ext, ".gena") ||
           EqualsIgnoreCase(ext, ".genasset");
}

[[nodiscard]] bool EndsWithIgnoreCase(const char* text, const char* suffix)
{
    if (text == nullptr || suffix == nullptr)
    {
        return false;
    }

    const usize textLen = std::strlen(text);
    const usize suffixLen = std::strlen(suffix);
    if (suffixLen == 0 || textLen < suffixLen)
    {
        return false;
    }

    const char* start = text + (textLen - suffixLen);
    for (usize i = 0; i < suffixLen; ++i)
    {
        if (ToLowerAscii(start[i]) != ToLowerAscii(suffix[i]))
        {
            return false;
        }
    }

    return true;
}

[[nodiscard]] bool IsHiddenArtifactFileName(const char* fileName)
{
    return EndsWithIgnoreCase(fileName, ".gena") ||
           EndsWithIgnoreCase(fileName, ".genasset");
}

[[nodiscard]] bool IsInternalArtifactPath(const char* path)
{
    if (path == nullptr || path[0] == '\0')
    {
        return false;
    }

    return ContainsIgnoreCase(path, "/library/") ||
           ContainsIgnoreCase(path, "\\library\\") ||
           ContainsIgnoreCase(path, "/.genesiscache/") ||
           ContainsIgnoreCase(path, "\\.genesiscache\\") ||
           EndsWithIgnoreCase(path, ".gena") ||
           EndsWithIgnoreCase(path, ".genasset");
}

[[nodiscard]] bool IsInternalDirectoryName(const char* name)
{
    return EqualsIgnoreCase(name, "Library") || EqualsIgnoreCase(name, ".GenesisCache");
}

[[nodiscard]] const char* GetLogicalAssetTypeLabel(Asset::GenaAssetType type)
{
    switch (type)
    {
        case Asset::GenaAssetType::Mesh:     return "Mesh Asset";
        case Asset::GenaAssetType::Texture:  return "Texture Asset";
        case Asset::GenaAssetType::Shader:   return "Shader Asset";
        case Asset::GenaAssetType::Material: return "Material Asset";
        case Asset::GenaAssetType::Scene:    return "Scene Asset";
        case Asset::GenaAssetType::Animation:return "Animation Asset";
        case Asset::GenaAssetType::Skeleton: return "Skeleton Asset";
        case Asset::GenaAssetType::Animator: return "Animator Asset";
        default:                             return "Asset";
    }
}

[[nodiscard]] ImVec4 LerpColor(const ImVec4& a, const ImVec4& b, f32 t)
{
    if (t < 0.0f)
    {
        t = 0.0f;
    }
    else if (t > 1.0f)
    {
        t = 1.0f;
    }

    return ImVec4(
        a.x + ((b.x - a.x) * t),
        a.y + ((b.y - a.y) * t),
        a.z + ((b.z - a.z) * t),
        a.w + ((b.w - a.w) * t));
}

[[nodiscard]] u64 BuildAssetKey(Asset::AssetID assetId)
{
    return assetId.high ^ (assetId.low + 0x9e3779b97f4a7c15ull + (assetId.high << 6ull) + (assetId.high >> 2ull));
}

[[nodiscard]] bool IsAudioExtension(const char* ext)
{
    return EqualsIgnoreCase(ext, ".wav")
        || EqualsIgnoreCase(ext, ".mp3")
        || EqualsIgnoreCase(ext, ".ogg")
        || EqualsIgnoreCase(ext, ".flac");
}

[[nodiscard]] const char* GetEntryFontAwesomeIcon(const AssetBrowserEntry& entry)
{
    if (entry.isDirectory)
    {
        return ICON_FA_FOLDER;
    }

    if (IsAudioExtension(entry.extension))
    {
        return ICON_FA_MUSIC;
    }

    if (EqualsIgnoreCase(entry.extension, ".lua"))
    {
        return ICON_FA_FILE_CODE;
    }

    if (EqualsIgnoreCase(entry.extension, ".gscript"))
    {
        return ICON_FA_FILE_CODE;
    }

    switch (entry.assetType)
    {
        case Asset::GenaAssetType::Mesh:     return ICON_FA_CUBE;
        case Asset::GenaAssetType::Texture:  return ICON_FA_FILE_IMAGE;
        case Asset::GenaAssetType::Shader:   return ICON_FA_FILE_CODE;
        case Asset::GenaAssetType::Material: return ICON_FA_LAYER_GROUP;
        case Asset::GenaAssetType::Scene:    return ICON_FA_FILE_LINES;
        case Asset::GenaAssetType::Animation:return ICON_FA_PLAY;
        case Asset::GenaAssetType::Skeleton: return ICON_FA_CIRCLE;
        case Asset::GenaAssetType::Animator: return ICON_FA_GEAR;
        default:                             return ICON_FA_FILE;
    }
}

[[nodiscard]] bool IsRasterTextureExtension(const char* ext)
{
    return EqualsIgnoreCase(ext, ".png")
        || EqualsIgnoreCase(ext, ".jpg")
        || EqualsIgnoreCase(ext, ".jpeg")
        || EqualsIgnoreCase(ext, ".tga")
        || EqualsIgnoreCase(ext, ".bmp");
}

[[nodiscard]] u64 BuildPathKey(const char* path)
{
    if (path == nullptr || path[0] == '\0')
    {
        return 0;
    }

    static constexpr u64 kFnvOffset = 1469598103934665603ull;
    static constexpr u64 kFnvPrime  = 1099511628211ull;

    u64 hash = kFnvOffset;
    for (const char* p = path; *p != '\0'; ++p)
    {
        hash ^= static_cast<u8>(*p);
        hash *= kFnvPrime;
    }
    return hash;
}

[[nodiscard]] bool TryUploadImageThumbnailFromSource(const AssetBrowserEntry& entry,
                                                     Render::Renderer& renderer,
                                                     void*& outTextureId,
                                                     u32& outTextureIndex)
{
    outTextureId = nullptr;
    outTextureIndex = 0;

    if (entry.relativePath[0] == '\0' || !IsRasterTextureExtension(entry.extension))
    {
        return false;
    }

    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc* pixels = stbi_load(entry.relativePath, &width, &height, &channels, 4);
    if (pixels == nullptr || width <= 0 || height <= 0)
    {
        if (pixels != nullptr)
        {
            stbi_image_free(pixels);
        }
        return false;
    }

    const usize pixelBytes = static_cast<usize>(width) * static_cast<usize>(height) * 4u;
    const bool uploaded = renderer.RegisterRuntimeTextureRgba8ImGui(
        Span<const u8>(reinterpret_cast<const u8*>(pixels), pixelBytes),
        static_cast<u32>(width),
        static_cast<u32>(height),
        outTextureIndex,
        outTextureId,
        false);

    stbi_image_free(pixels);
    return uploaded && outTextureId != nullptr;
}

void BuildLogicalDisplayName(const AssetBrowserEntry& entry, char* outLabel, usize outLabelSize)
{
    if (outLabel == nullptr || outLabelSize == 0)
    {
        return;
    }

    if (entry.isDirectory)
    {
        std::snprintf(outLabel, outLabelSize, "%s", entry.name);
        return;
    }

    if (!entry.isSourceAsset)
    {
        std::snprintf(outLabel, outLabelSize, "%s", entry.name);
        return;
    }

    const char* ext = std::strrchr(entry.name, '.');
    usize stemLen = std::strlen(entry.name);
    if (ext != nullptr)
    {
        stemLen = static_cast<usize>(ext - entry.name);
    }

    const char* typeLabel = GetLogicalAssetTypeLabel(entry.assetType);
    std::snprintf(outLabel,
                  outLabelSize,
                  "%.*s (%s)",
                  static_cast<int>(stemLen),
                  entry.name,
                  typeLabel);
}

void BuildGridCardFooterLabel(const AssetBrowserEntry& entry, char* outLabel, usize outLabelSize)
{
    if (outLabel == nullptr || outLabelSize == 0)
    {
        return;
    }

    if (entry.isDirectory)
    {
        std::snprintf(outLabel, outLabelSize, "%s", "Folder");
        return;
    }

    if (EqualsIgnoreCase(entry.extension, ".lua"))
    {
        std::snprintf(outLabel, outLabelSize, "%s", "Script File");
        return;
    }

    if (IsAudioExtension(entry.extension))
    {
        std::snprintf(outLabel, outLabelSize, "%s", "Audio File");
        return;
    }

    if (entry.isSourceAsset || entry.assetType != Asset::GenaAssetType::Unknown)
    {
        std::snprintf(outLabel, outLabelSize, "%s", GetLogicalAssetTypeLabel(entry.assetType));
        return;
    }

    std::snprintf(outLabel, outLabelSize, "%s", "File");
}

void BuildGridCardTitleLabel(const AssetBrowserEntry& entry, char* outLabel, usize outLabelSize)
{
    if (outLabel == nullptr || outLabelSize == 0)
    {
        return;
    }

    if (entry.isDirectory)
    {
        std::snprintf(outLabel, outLabelSize, "%s", entry.name);
        return;
    }

    const char* ext = std::strrchr(entry.name, '.');
    const usize nameLen = std::strlen(entry.name);
    usize stemLen = nameLen;
    if (ext != nullptr && ext > entry.name)
    {
        stemLen = static_cast<usize>(ext - entry.name);
    }

    if (stemLen == 0)
    {
        std::snprintf(outLabel, outLabelSize, "%s", entry.name);
        return;
    }

    std::snprintf(outLabel,
                  outLabelSize,
                  "%.*s",
                  static_cast<int>(stemLen),
                  entry.name);
}

void BuildEllipsizedLabel(const char* text,
                         f32 maxWidth,
                         f32 fontSize,
                         char* outLabel,
                         usize outLabelSize)
{
    if (outLabel == nullptr || outLabelSize == 0)
    {
        return;
    }

    outLabel[0] = '\0';
    if (text == nullptr || text[0] == '\0' || maxWidth <= 0.0f)
    {
        return;
    }

    ImFont* font = ImGui::GetFont();
    const f32 resolvedFontSize = (fontSize > 0.0f) ? fontSize : ImGui::GetFontSize();

    const usize sourceLen = std::strlen(text);
    const usize copyLen = (sourceLen < outLabelSize - 1) ? sourceLen : (outLabelSize - 1);
    std::memcpy(outLabel, text, copyLen);
    outLabel[copyLen] = '\0';

    if (font->CalcTextSizeA(resolvedFontSize, 10000.0f, 0.0f, outLabel).x <= maxWidth)
    {
        return;
    }

    if (outLabelSize <= 4)
    {
        return;
    }

    for (usize visibleLen = copyLen; visibleLen > 0; --visibleLen)
    {
        const usize prefixLen = (visibleLen > 3) ? (visibleLen - 3) : 0;
        if (prefixLen == 0)
        {
            std::snprintf(outLabel, outLabelSize, "%s", "...");
        }
        else
        {
            std::memcpy(outLabel, text, prefixLen);
            outLabel[prefixLen + 0] = '.';
            outLabel[prefixLen + 1] = '.';
            outLabel[prefixLen + 2] = '.';
            outLabel[prefixLen + 3] = '\0';
        }

        if (font->CalcTextSizeA(resolvedFontSize, 10000.0f, 0.0f, outLabel).x <= maxWidth)
        {
            return;
        }
    }
}

[[nodiscard]] bool CanPublishLogicalAssetPayload(const AssetBrowserEntry& entry)
{
    const bool canDragLuaScript =
        !entry.isDirectory &&
        entry.isSourceAsset &&
        EqualsIgnoreCase(entry.extension, ".lua");

    const bool canDragLogicalAsset =
        !entry.isDirectory &&
        entry.isSourceAsset &&
        IsSpawnableAssetType(entry.assetType) &&
        (entry.assetId.IsValid() || IsPrefabExtension(entry.extension));

    return canDragLuaScript || canDragLogicalAsset;
}

void BuildAssetEntryDragDropPayload(const AssetBrowserEntry& entry,
                                    AssetDragDropPayload& outPayload)
{
    outPayload = {};
    outPayload.assetId = entry.assetId;
    outPayload.assetType = entry.assetType;
    std::snprintf(outPayload.sourcePath,
                  sizeof(outPayload.sourcePath),
                  "%s",
                  entry.relativePath);

    if (entry.isDirectory)
    {
        std::snprintf(outPayload.runtimePath,
                      sizeof(outPayload.runtimePath),
                      "%s",
                      entry.relativePath);
        return;
    }

    if (entry.isSourceAsset && EqualsIgnoreCase(entry.extension, ".lua"))
    {
        std::snprintf(outPayload.runtimePath,
                      sizeof(outPayload.runtimePath),
                      "%s",
                      entry.relativePath);
        return;
    }

    if (IsPrefabExtension(entry.extension))
    {
        std::snprintf(outPayload.runtimePath,
                      sizeof(outPayload.runtimePath),
                      "%s",
                      entry.relativePath);
        return;
    }

    if (CanPublishLogicalAssetPayload(entry) && entry.runtimePath[0] != '\0')
    {
        std::snprintf(outPayload.runtimePath,
                      sizeof(outPayload.runtimePath),
                      "%s",
                      entry.runtimePath);
        return;
    }

    std::snprintf(outPayload.runtimePath,
                  sizeof(outPayload.runtimePath),
                  "%s",
                  entry.relativePath);
}

[[nodiscard]] Asset::GenaAssetType DetectTypeFromSourceExt(const char* ext)
{
    if (std::strcmp(ext, ".png")  == 0 ||
        std::strcmp(ext, ".jpg")  == 0 ||
        std::strcmp(ext, ".jpeg") == 0 ||
        std::strcmp(ext, ".tga")  == 0 ||
        std::strcmp(ext, ".bmp")  == 0)
    {
        return Asset::GenaAssetType::Texture;
    }
    if (std::strcmp(ext, ".gltf") == 0 ||
        std::strcmp(ext, ".glb")  == 0 ||
        std::strcmp(ext, ".fbx")  == 0 ||
        std::strcmp(ext, ".obj")  == 0 ||
        std::strcmp(ext, ".dae")  == 0 ||
        std::strcmp(ext, ".3ds")  == 0 ||
        std::strcmp(ext, ".ply")  == 0 ||
        std::strcmp(ext, ".stl")  == 0 ||
        std::strcmp(ext, ".x")    == 0 ||
        std::strcmp(ext, ".blend") == 0)
    {
        return Asset::GenaAssetType::Mesh;
    }
    if (std::strcmp(ext, ".gmat") == 0)
    {
        return Asset::GenaAssetType::Material;
    }
    if (std::strcmp(ext, ".gfab") == 0)
    {
        return Asset::GenaAssetType::Scene;
    }
    if (std::strcmp(ext, ".ganimator") == 0)
    {
        return Asset::GenaAssetType::Animator;
    }

    return Asset::GenaAssetType::Unknown;
}

[[nodiscard]] bool CreateMaterialSourceAsset(const char* currentDir, Asset::AssetImporter* importer)
{
    if (currentDir == nullptr || currentDir[0] == '\0')
    {
        return false;
    }

    static constexpr const char* kMaterialTemplate =
        "GENESIS_GMAT 1\n"
        "materialType=0\n"
        "alphaType=0\n"
        "roughness=0.5\n"
        "specular=0.5\n"
        "metallic=0\n"
        "alphaCutoff=0.5\n"
        "baseColor=1 1 1 1\n"
        "textureIndex=0\n";

    char fileName[64] = {};
    char filePath[1024] = {};

    for (u32 i = 0; i < 1000; ++i)
    {
        if (i == 0)
        {
            std::snprintf(fileName, sizeof(fileName), "NewMaterial.gmat");
        }
        else
        {
            std::snprintf(fileName, sizeof(fileName), "NewMaterial_%03u.gmat", i);
        }

        std::snprintf(filePath, sizeof(filePath), "%s/%s", currentDir, fileName);
        if (!Platform::FileExists(StringView(filePath)))
        {
            auto writeResult = Platform::WriteFileText(
                StringView(filePath),
                StringView(kMaterialTemplate));

            if (writeResult.IsError())
            {
                GEN_LOG_WARN(kLogCategory, "[AssetBrowser] Failed to create material: %s", filePath);
                return false;
            }

            if (importer != nullptr)
            {
                static_cast<void>(importer->RequestReimport(
                    StringView(filePath),
                    StringView(),
                    Asset::GenaAssetType::Material));
            }

            GEN_LOG_INFO(kLogCategory, "[AssetBrowser] Created material: %s", filePath);
            return true;
        }
    }

    GEN_LOG_WARN(kLogCategory, "[AssetBrowser] Failed to create material: no available name");
    return false;
}

[[nodiscard]] bool CreateAnimatorSourceAsset(const char* currentDir, Asset::AssetImporter* importer)
{
    if (currentDir == nullptr || currentDir[0] == '\0')
    {
        return false;
    }

    char fileName[64] = {};
    char filePath[1024] = {};

    for (u32 i = 0; i < 1000; ++i)
    {
        if (i == 0)
        {
            std::snprintf(fileName, sizeof(fileName), "NewAnimator.ganimator");
        }
        else
        {
            std::snprintf(fileName, sizeof(fileName), "NewAnimator_%03u.ganimator", i);
        }

        std::snprintf(filePath, sizeof(filePath), "%s/%s", currentDir, fileName);
        if (!Platform::FileExists(StringView(filePath)))
        {
            Scene::AnimatorComponent defaultAnimator{};
            if (!Scene::SaveAnimatorToGanimator(filePath, defaultAnimator))
            {
                GEN_LOG_WARN(kLogCategory, "[AssetBrowser] Failed to create animator: %s", filePath);
                return false;
            }

            if (importer != nullptr)
            {
                static_cast<void>(importer->RequestReimport(
                    StringView(filePath),
                    StringView(),
                    Asset::GenaAssetType::Animator));
            }

            GEN_LOG_INFO(kLogCategory, "[AssetBrowser] Created animator: %s", filePath);
            return true;
        }
    }

    GEN_LOG_WARN(kLogCategory, "[AssetBrowser] Failed to create animator: no available name");
    return false;
}

[[nodiscard]] bool CreateFlowGraphSourceAsset(const char* currentDir)
{
    if (currentDir == nullptr || currentDir[0] == '\0')
    {
        return false;
    }

    char fileName[64] = {};
    char filePath[1024] = {};

    for (u32 i = 0; i < 1000; ++i)
    {
        if (i == 0)
        {
            std::snprintf(fileName, sizeof(fileName), "NewFlowGraph.gscript");
        }
        else
        {
            std::snprintf(fileName, sizeof(fileName), "NewFlowGraph_%03u.gscript", i);
        }

        std::snprintf(filePath, sizeof(filePath), "%s/%s", currentDir, fileName);
        if (!Platform::FileExists(StringView(filePath)))
        {
            Scene::FlowScriptGraph defaultGraph{};
            static_cast<void>(Scene::EnsureDefaultFlowScriptGraphNodes(defaultGraph));
            if (!Scene::SaveFlowScriptGraph(defaultGraph, filePath))
            {
                GEN_LOG_WARN(kLogCategory, "[AssetBrowser] Failed to create flow graph: %s", filePath);
                return false;
            }

            GEN_LOG_INFO(kLogCategory, "[AssetBrowser] Created flow graph: %s", filePath);
            return true;
        }
    }

    GEN_LOG_WARN(kLogCategory, "[AssetBrowser] Failed to create flow graph: no available name");
    return false;
}

void NormalizeSlashes(std::string& path)
{
    for (char& c : path)
    {
        if (c == '\\')
        {
            c = '/';
        }
    }
}

[[nodiscard]] bool IsPathPrefix(const char* path, const char* prefix)
{
    if (path == nullptr || prefix == nullptr)
    {
        return false;
    }

    const usize prefixLen = std::strlen(prefix);
    if (prefixLen == 0)
    {
        return false;
    }

    if (std::strncmp(path, prefix, prefixLen) != 0)
    {
        return false;
    }

    const char next = path[prefixLen];
    return next == '\0' || next == '/' || next == '\\';
}

void RemapPathPrefix(char* pathBuffer,
                     usize pathBufferSize,
                     const char* oldPrefix,
                     const char* newPrefix)
{
    if (pathBuffer == nullptr || pathBufferSize == 0 ||
        oldPrefix == nullptr || oldPrefix[0] == '\0' ||
        newPrefix == nullptr || newPrefix[0] == '\0')
    {
        return;
    }

    if (!IsPathPrefix(pathBuffer, oldPrefix))
    {
        return;
    }

    const usize oldPrefixLen = std::strlen(oldPrefix);
    const char* suffix = pathBuffer + oldPrefixLen;

    char remapped[1024] = {};
    std::snprintf(remapped, sizeof(remapped), "%s%s", newPrefix, suffix);

    const usize remappedLen = std::strlen(remapped);
    const usize copyLen = (remappedLen < pathBufferSize - 1) ? remappedLen : (pathBufferSize - 1);
    std::memcpy(pathBuffer, remapped, copyLen);
    pathBuffer[copyLen] = '\0';
}

void QueueReimportForRenamedPath(const std::filesystem::path& newPath,
                                 Asset::AssetImporter* importer)
{
    if (importer == nullptr)
    {
        return;
    }

    std::error_code ec;
    if (std::filesystem::is_directory(newPath, ec))
    {
        ec.clear();
        for (std::filesystem::recursive_directory_iterator it(newPath, ec), end;
             it != end && !ec;
             it.increment(ec))
        {
            if (ec || !it->is_regular_file(ec))
            {
                continue;
            }

            std::string sourcePath = it->path().string();
            NormalizeSlashes(sourcePath);

            const std::filesystem::path extPath = it->path().extension();
            std::string ext = extPath.string();
            for (char& c : ext)
            {
                if (c >= 'A' && c <= 'Z')
                {
                    c = static_cast<char>(c + 32);
                }
            }

            if (!IsSourceAssetExtension(ext.c_str()))
            {
                continue;
            }

            (void)importer->RequestReimport(
                StringView(sourcePath.c_str()),
                StringView(),
                Asset::GenaAssetType::Unknown);
        }
        return;
    }

    if (std::filesystem::is_regular_file(newPath, ec))
    {
        std::string sourcePath = newPath.string();
        NormalizeSlashes(sourcePath);

        std::string ext = newPath.extension().string();
        for (char& c : ext)
        {
            if (c >= 'A' && c <= 'Z')
            {
                c = static_cast<char>(c + 32);
            }
        }

        if (IsSourceAssetExtension(ext.c_str()))
        {
            (void)importer->RequestReimport(
                StringView(sourcePath.c_str()),
                StringView(),
                Asset::GenaAssetType::Unknown);
        }
    }
}

} // anonymous namespace

void AssetBrowserPanel::Initialize(StringView assetRoot, Asset::AssetDatabase* database)
{
    if (assetRoot.IsEmpty())
    {
        GEN_LOG_WARN(kLogCategory, "[AssetBrowser] Empty asset root path");
        return;
    }

    const usize copyLen = (assetRoot.Length() < sizeof(m_assetRoot) - 1)
                            ? assetRoot.Length()
                            : sizeof(m_assetRoot) - 1;
    std::memcpy(m_assetRoot, assetRoot.Data(), copyLen);
    m_assetRoot[copyLen] = '\0';

    std::memcpy(m_currentDir, m_assetRoot, copyLen);
    m_currentDir[copyLen] = '\0';
    NormalizePathSlashes(m_assetRoot);
    NormalizePathSlashes(m_currentDir);

    m_selectedPath[0] = '\0';
    std::memset(m_selectedEntries, 0, sizeof(m_selectedEntries));
    m_selectedEntryCount = 0;
    m_dragPath[0] = '\0';
    m_isDragging = false;
    m_requestOpenMaterialEditor = false;
    m_requestOpenScene = false;
    m_requestOpenAnimationSystem = false;
    m_sceneOpenRequestPath[0] = '\0';
    m_requestImportAssets = false;
    m_importRequestDirectory[0] = '\0';

    m_assetDatabase = database;
    m_initialized   = true;
    m_needsRefresh  = true;
    InvalidatePreviewCaches();

    GEN_LOG_INFO(kLogCategory, "[AssetBrowser] Initialized with root: %s", m_assetRoot);
}

bool AssetBrowserPanel::ConsumeOpenAnimationSystemRequest()
{
    const bool requested = m_requestOpenAnimationSystem;
    m_requestOpenAnimationSystem = false;
    return requested;
}

bool AssetBrowserPanel::ConsumeOpenFlowGraphRequest()
{
    const bool requested = m_requestOpenFlowGraph;
    m_requestOpenFlowGraph = false;
    return requested;
}

bool AssetBrowserPanel::Draw(PanelDrawContext& ctx, bool* pOpen, Asset::AssetImporter* importer, Platform::FileWatcher* watcher)
{
    (void)watcher;
    EditorState& state = ctx.editorState;
    ECS::Registry* registry = ctx.engineContext.registry;

    if (!ImGui::Begin("Asset Browser", pOpen))
    {
        ImGui::End();
        return false;
    }

    if (!m_initialized)
    {
        ImGui::TextDisabled("Asset browser not initialized.");
        ImGui::TextDisabled("Set project asset directory to enable.");
        ImGui::End();
        return false;
    }

    EnsurePreviewSystems(ctx);

    if (m_needsRefresh)
    {
        InvalidatePreviewCaches();
        if (m_assetDatabase != nullptr)
        {
            m_assetDatabase->ScanDirectory(StringView(m_assetRoot));
        }
        ScanDirectory(StringView(m_currentDir));
        m_needsRefresh = false;
    }

    {
        const bool canGoBack = (std::strcmp(m_currentDir, m_assetRoot) != 0);
        if (!canGoBack) { ImGui::BeginDisabled(); }
        if (ImGui::Button("<"))
        {
            const usize len = std::strlen(m_currentDir);
            if (len > 0)
            {
                usize sepPos = len;
                for (usize i = len - 1; i > 0; --i)
                {
                    if (m_currentDir[i] == '/' || m_currentDir[i] == '\\')
                    {
                        sepPos = i;
                        break;
                    }
                }
                if (sepPos < len)
                {
                    m_currentDir[sepPos] = '\0';
                    m_needsRefresh = true;
                }
            }
        }
        if (!canGoBack) { ImGui::EndDisabled(); }

        ImGui::SameLine();
        if (ImGui::Button("Refresh"))
        {
            m_needsRefresh = true;
        }

        ImGui::SameLine();
        if (ImGui::Button(m_showListView ? "Grid" : "List"))
        {
            m_showListView = !m_showListView;
        }

        ImGui::SameLine();
        if (!m_showListView)
        {
            ImGui::SetNextItemWidth(100.0f);
            ImGui::SliderFloat("Size", &m_thumbnailSize, 48.0f, 128.0f, "%.0f");
            ImGui::SameLine();
        }

        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
        ImGui::InputTextWithHint("##Filter", "Search assets...", m_searchFilter, sizeof(m_searchFilter));
    }

    DrawBreadcrumbs();
    ImGui::Separator();

    constexpr f32 kTreeWidth = 180.0f;
    ImGui::BeginChild("DirTree", ImVec2(kTreeWidth, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX);
    DrawDirectoryTree(StringView(m_assetRoot), importer);
    ImGui::EndChild();

    ImGui::SameLine();

    ImGui::BeginChild("ContentArea", ImVec2(0, 0), ImGuiChildFlags_None);
    DrawContentArea(ctx, importer);
    DrawContextMenu(ctx, importer);
    DrawRenamePopup(importer);
    ImGui::EndChild();

    ImGui::End();
    return false;
}

void AssetBrowserPanel::Refresh()
{
    m_needsRefresh = true;
    InvalidatePreviewCaches();
}

StringView AssetBrowserPanel::GetSelectedAssetPath() const
{
    if (m_selectedPath[0] == '\0')
    {
        for (u32 i = 0; i < m_entryCount; ++i)
        {
            if (m_selectedEntries[i])
            {
                return StringView(m_entries[i].relativePath);
            }
        }
        return StringView();
    }

    return StringView(m_selectedPath);
}

StringView AssetBrowserPanel::GetDragPayloadPath() const
{
    if (m_dragPath[0] == '\0')
    {
        return StringView();
    }

    return StringView(m_dragPath);
}

bool AssetBrowserPanel::IsPathSelected(const char* path) const
{
    if (path == nullptr || path[0] == '\0')
    {
        return false;
    }

    for (u32 i = 0; i < m_entryCount; ++i)
    {
        if (std::strcmp(m_entries[i].relativePath, path) == 0)
        {
            return m_selectedEntries[i];
        }
    }

    return (m_selectedPath[0] != '\0' && std::strcmp(m_selectedPath, path) == 0);
}

void AssetBrowserPanel::SelectSinglePath(const char* path)
{
    std::memset(m_selectedEntries, 0, sizeof(m_selectedEntries));
    m_selectedEntryCount = 0;
    m_selectedPath[0] = '\0';

    if (path == nullptr || path[0] == '\0')
    {
        return;
    }

    std::snprintf(m_selectedPath, sizeof(m_selectedPath), "%s", path);
    for (u32 i = 0; i < m_entryCount; ++i)
    {
        if (std::strcmp(m_entries[i].relativePath, path) == 0)
        {
            m_selectedEntries[i] = true;
            m_selectedEntryCount = 1;
            break;
        }
    }
}

void AssetBrowserPanel::AddSelectedPath(const char* path)
{
    if (path == nullptr || path[0] == '\0')
    {
        return;
    }

    std::snprintf(m_selectedPath, sizeof(m_selectedPath), "%s", path);

    for (u32 i = 0; i < m_entryCount; ++i)
    {
        if (std::strcmp(m_entries[i].relativePath, path) != 0)
        {
            continue;
        }

        if (!m_selectedEntries[i])
        {
            m_selectedEntries[i] = true;
            ++m_selectedEntryCount;
        }
        return;
    }
}

void AssetBrowserPanel::RemoveSelectedPath(const char* path)
{
    if (path == nullptr || path[0] == '\0')
    {
        return;
    }

    for (u32 i = 0; i < m_entryCount; ++i)
    {
        if (std::strcmp(m_entries[i].relativePath, path) == 0 && m_selectedEntries[i])
        {
            m_selectedEntries[i] = false;
            if (m_selectedEntryCount > 0)
            {
                --m_selectedEntryCount;
            }
            break;
        }
    }

    if (m_selectedPath[0] != '\0' && std::strcmp(m_selectedPath, path) == 0)
    {
        m_selectedPath[0] = '\0';
    }

    if (m_selectedPath[0] == '\0')
    {
        for (u32 i = 0; i < m_entryCount; ++i)
        {
            if (m_selectedEntries[i])
            {
                std::snprintf(m_selectedPath, sizeof(m_selectedPath), "%s", m_entries[i].relativePath);
                return;
            }
        }
    }
}

void AssetBrowserPanel::ToggleSelectedPath(const char* path)
{
    if (IsPathSelected(path))
    {
        RemoveSelectedPath(path);
        return;
    }

    AddSelectedPath(path);
}

void AssetBrowserPanel::RemoveSelectionForDeletedPath(const char* deletedPath)
{
    if (deletedPath == nullptr || deletedPath[0] == '\0')
    {
        return;
    }

    for (u32 i = 0; i < m_entryCount; ++i)
    {
        if (m_selectedEntries[i] && IsPathPrefix(m_entries[i].relativePath, deletedPath))
        {
            m_selectedEntries[i] = false;
            if (m_selectedEntryCount > 0)
            {
                --m_selectedEntryCount;
            }
        }
    }

    if (m_selectedPath[0] != '\0' && IsPathPrefix(m_selectedPath, deletedPath))
    {
        m_selectedPath[0] = '\0';
    }

    if (m_selectedPath[0] == '\0')
    {
        for (u32 i = 0; i < m_entryCount; ++i)
        {
            if (m_selectedEntries[i])
            {
                std::snprintf(m_selectedPath, sizeof(m_selectedPath), "%s", m_entries[i].relativePath);
                break;
            }
        }
    }
}

void AssetBrowserPanel::RemapSelectionPathPrefix(const char* oldPrefix, const char* newPrefix)
{
    if (oldPrefix == nullptr || oldPrefix[0] == '\0' ||
        newPrefix == nullptr || newPrefix[0] == '\0')
    {
        return;
    }

    RemapPathPrefix(m_selectedPath, sizeof(m_selectedPath), oldPrefix, newPrefix);

    // Current directory cache still reflects pre-remap paths until refresh.
    std::memset(m_selectedEntries, 0, sizeof(m_selectedEntries));
    m_selectedEntryCount = 0;
}

u32 AssetBrowserPanel::CollectSelectedEntries(const AssetBrowserEntry& contextEntry,
                                              AssetBrowserEntry* outEntries,
                                              u32 outCapacity,
                                              bool includeDirectories,
                                              bool includeFiles) const
{
    if (outEntries == nullptr || outCapacity == 0)
    {
        return 0;
    }

    auto includeEntry = [includeDirectories, includeFiles](const AssetBrowserEntry& entry) -> bool
    {
        if (entry.isDirectory)
        {
            return includeDirectories;
        }
        return includeFiles;
    };

    u32 outCount = 0;
    const bool hasSelectedInCurrentDirectory = (m_selectedEntryCount > 0);
    for (u32 i = 0; i < m_entryCount && outCount < outCapacity; ++i)
    {
        const AssetBrowserEntry& entry = m_entries[i];
        if (!m_selectedEntries[i])
        {
            continue;
        }
        if (!includeEntry(entry))
        {
            continue;
        }

        outEntries[outCount++] = entry;
    }

    if (outCount > 0)
    {
        return outCount;
    }

    if (hasSelectedInCurrentDirectory)
    {
        return 0;
    }

    if (includeEntry(contextEntry))
    {
        outEntries[0] = contextEntry;
        return 1;
    }

    return 0;
}

bool AssetBrowserPanel::DeleteSelectionOrEntry(const AssetBrowserEntry& contextEntry)
{
    const bool hasSelection = (m_selectedEntryCount > 0);

    bool deletedAny = false;
    for (u32 i = 0; i < m_entryCount; ++i)
    {
        const AssetBrowserEntry& target = m_entries[i];
        const bool isTarget = hasSelection
            ? m_selectedEntries[i]
            : (std::strcmp(target.relativePath, contextEntry.relativePath) == 0);
        if (!isTarget)
        {
            continue;
        }

        if (!DeleteAssetBrowserEntryOnDisk(target, m_assetRoot))
        {
            if (!hasSelection)
            {
                break;
            }
            continue;
        }

        deletedAny = true;
        RemoveSelectionForDeletedPath(target.relativePath);
        if (IsPathPrefix(m_dragPath, target.relativePath))
        {
            m_dragPath[0] = '\0';
            m_isDragging = false;
        }

        if (!hasSelection)
        {
            break;
        }
    }

    if (deletedAny)
    {
        m_needsRefresh = true;
    }

    return deletedAny;
}

bool AssetBrowserPanel::DuplicateSelectionOrEntry(const AssetBrowserEntry& contextEntry,
                                                  Asset::AssetImporter* importer)
{
    const bool hasSelection = (m_selectedEntryCount > 0);

    bool duplicatedAny = false;
    for (u32 i = 0; i < m_entryCount; ++i)
    {
        const AssetBrowserEntry& target = m_entries[i];
        const bool isTarget = hasSelection
            ? m_selectedEntries[i]
            : (std::strcmp(target.relativePath, contextEntry.relativePath) == 0);
        if (!isTarget)
        {
            continue;
        }

        if (target.isDirectory)
        {
            if (!hasSelection)
            {
                break;
            }
            continue;
        }

        std::filesystem::path duplicatedPath;
        if (!DuplicateFileOnDisk(target.relativePath, duplicatedPath))
        {
            if (!hasSelection)
            {
                break;
            }
            continue;
        }

        duplicatedAny = true;
        QueueReimportForRenamedPath(duplicatedPath, importer);

        if (!hasSelection)
        {
            break;
        }
    }

    if (duplicatedAny)
    {
        m_needsRefresh = true;
    }

    return duplicatedAny;
}

void AssetBrowserPanel::DrawEntryContextMenu(const AssetBrowserEntry& entry,
                                             Asset::AssetImporter* importer)
{
    if (!ImGui::BeginPopupContextItem())
    {
        return;
    }

    if (!IsPathSelected(entry.relativePath))
    {
        SelectSinglePath(entry.relativePath);
    }

    const bool hasSelection = (m_selectedEntryCount > 0);

    auto isContextTarget = [&](u32 index) -> bool
    {
        if (index >= m_entryCount)
        {
            return false;
        }

        if (hasSelection)
        {
            return m_selectedEntries[index];
        }

        return std::strcmp(m_entries[index].relativePath, entry.relativePath) == 0;
    };

    u32 activeCount = 0;
    u32 duplicateCount = 0;
    bool hasAnySourceAsset = false;
    const AssetBrowserEntry* singleActive = nullptr;

    for (u32 i = 0; i < m_entryCount; ++i)
    {
        if (!isContextTarget(i))
        {
            continue;
        }

        const AssetBrowserEntry& target = m_entries[i];
        ++activeCount;
        if (activeCount == 1)
        {
            singleActive = &target;
        }

        if (!target.isDirectory)
        {
            ++duplicateCount;
        }
        if (target.isSourceAsset)
        {
            hasAnySourceAsset = true;
        }
    }

    if (activeCount == 0)
    {
        activeCount = 1;
        singleActive = &entry;
        if (!entry.isDirectory)
        {
            duplicateCount = 1;
        }
        hasAnySourceAsset = entry.isSourceAsset;
    }

    const bool canDuplicate = (duplicateCount > 0);
    const bool canRename = (activeCount == 1);
    const bool canDelete = (activeCount > 0);

    if (!canDuplicate)
    {
        ImGui::BeginDisabled();
    }
    if (ImGui::MenuItem("Duplicate"))
    {
        static_cast<void>(DuplicateSelectionOrEntry(entry, importer));
    }
    if (!canDuplicate)
    {
        ImGui::EndDisabled();
    }

    if (!canRename)
    {
        ImGui::BeginDisabled();
    }
    if (ImGui::MenuItem("Rename"))
    {
        if (singleActive != nullptr)
        {
            std::snprintf(m_renameSourcePath, sizeof(m_renameSourcePath), "%s", singleActive->relativePath);
            std::snprintf(m_renameNewName, sizeof(m_renameNewName), "%s", singleActive->name);
        }
        m_openRenamePopup = true;
    }
    if (!canRename)
    {
        ImGui::EndDisabled();
    }

    if (!canDelete)
    {
        ImGui::BeginDisabled();
    }
    if (ImGui::MenuItem("Delete"))
    {
        static_cast<void>(DeleteSelectionOrEntry(entry));
    }
    if (!canDelete)
    {
        ImGui::EndDisabled();
    }

    if (importer != nullptr)
    {
        if (!hasAnySourceAsset)
        {
            ImGui::BeginDisabled();
        }
        const char* reimportLabel = (activeCount > 1) ? "Reimport Selected" : "Reimport";
        if (ImGui::MenuItem(reimportLabel))
        {
            if (hasSelection)
            {
                for (u32 i = 0; i < m_entryCount; ++i)
                {
                    if (!isContextTarget(i))
                    {
                        continue;
                    }

                    const AssetBrowserEntry& target = m_entries[i];
                    if (!target.isSourceAsset)
                    {
                        continue;
                    }

                    static_cast<void>(importer->RequestReimport(
                        StringView(target.relativePath),
                        StringView(),
                        Asset::GenaAssetType::Unknown));
                }
            }
            else if (entry.isSourceAsset)
            {
                static_cast<void>(importer->RequestReimport(
                    StringView(entry.relativePath),
                    StringView(),
                    Asset::GenaAssetType::Unknown));
            }
        }
        if (!hasAnySourceAsset)
        {
            ImGui::EndDisabled();
        }
    }

    if (activeCount != 1)
    {
        ImGui::BeginDisabled();
    }
    if (ImGui::MenuItem("Show in Explorer"))
    {
#ifdef _WIN32
        if (singleActive != nullptr)
        {
            ShowPathInExplorer(singleActive->relativePath);
        }
#endif
    }
    if (activeCount != 1)
    {
        ImGui::EndDisabled();
    }

    ImGui::EndPopup();
}

void AssetBrowserPanel::HandleEntryPressed(const AssetBrowserEntry& entry, bool ctrlHeld)
{
    if (ctrlHeld)
    {
        ToggleSelectedPath(entry.relativePath);
        return;
    }

    SelectSinglePath(entry.relativePath);
}

void AssetBrowserPanel::HandleEntryDoubleClicked(const AssetBrowserEntry& entry)
{
    if (entry.isDirectory)
    {
        std::memcpy(m_currentDir, entry.relativePath, std::strlen(entry.relativePath) + 1);
        m_needsRefresh = true;
        return;
    }

    SelectSinglePath(entry.relativePath);
    if (IsGmatSourceEntry(entry))
    {
        m_requestOpenMaterialEditor = true;
    }
    else if (IsAnimatorSourceEntry(entry))
    {
        m_requestOpenAnimationSystem = true;
    }
    else if (IsSceneSourceEntry(entry))
    {
        std::snprintf(m_sceneOpenRequestPath,
                      sizeof(m_sceneOpenRequestPath),
                      "%s",
                      entry.relativePath);
        m_requestOpenScene = true;
    }
    else if (IsFlowGraphSourceEntry(entry))
    {
        m_requestOpenFlowGraph = true;
    }
}

bool AssetBrowserPanel::TryMoveDraggedSelectionToDirectory(const char* draggedSourcePath,
                                                           const char* destinationDirectory,
                                                           Asset::AssetImporter* importer)
{
    if (draggedSourcePath == nullptr || draggedSourcePath[0] == '\0' ||
        destinationDirectory == nullptr || destinationDirectory[0] == '\0')
    {
        return false;
    }

    if (!IsPathSelected(draggedSourcePath) || m_selectedEntryCount <= 1)
    {
        return TryMoveEntryToDirectory(draggedSourcePath, destinationDirectory, importer);
    }

    u32 selectedIndices[kMaxEntries] = {};
    u32 selectedCount = 0;
    for (u32 i = 0; i < m_entryCount && selectedCount < kMaxEntries; ++i)
    {
        if (!m_selectedEntries[i])
        {
            continue;
        }

        selectedIndices[selectedCount] = i;
        ++selectedCount;
    }

    if (selectedCount == 0)
    {
        return TryMoveEntryToDirectory(draggedSourcePath, destinationDirectory, importer);
    }

    bool draggedPathIncluded = false;
    for (u32 i = 0; i < selectedCount; ++i)
    {
        const u32 entryIndex = selectedIndices[i];
        if (std::strcmp(m_entries[entryIndex].relativePath, draggedSourcePath) == 0)
        {
            draggedPathIncluded = true;
            break;
        }
    }

    if (!draggedPathIncluded)
    {
        return TryMoveEntryToDirectory(draggedSourcePath, destinationDirectory, importer);
    }

    bool keepRoots[kMaxEntries] = {};
    for (u32 i = 0; i < selectedCount; ++i)
    {
        keepRoots[i] = true;
    }

    for (u32 i = 0; i < selectedCount; ++i)
    {
        const char* candidatePath = m_entries[selectedIndices[i]].relativePath;
        const usize candidateLen = std::strlen(candidatePath);

        for (u32 j = 0; j < selectedCount; ++j)
        {
            if (i == j)
            {
                continue;
            }

            const char* otherPath = m_entries[selectedIndices[j]].relativePath;
            if (candidateLen > std::strlen(otherPath) && IsPathPrefix(candidatePath, otherPath))
            {
                keepRoots[i] = false;
                break;
            }
        }
    }

    bool movedAny = false;
    for (u32 i = 0; i < selectedCount; ++i)
    {
        if (!keepRoots[i])
        {
            continue;
        }

        const char* sourcePath = m_entries[selectedIndices[i]].relativePath;
        movedAny = TryMoveEntryToDirectory(sourcePath, destinationDirectory, importer) || movedAny;
    }

    return movedAny;
}

bool AssetBrowserPanel::ConsumeOpenMaterialEditorRequest()
{
    const bool requested = m_requestOpenMaterialEditor;
    m_requestOpenMaterialEditor = false;
    return requested;
}

bool AssetBrowserPanel::ConsumeOpenSceneRequest(char* outScenePath, usize outScenePathSize)
{
    if (!m_requestOpenScene)
    {
        return false;
    }

    m_requestOpenScene = false;
    if (outScenePath != nullptr && outScenePathSize > 0)
    {
        const usize len = std::strlen(m_sceneOpenRequestPath);
        const usize copyLen = (len < outScenePathSize - 1) ? len : (outScenePathSize - 1);
        std::memcpy(outScenePath, m_sceneOpenRequestPath, copyLen);
        outScenePath[copyLen] = '\0';
    }

    return true;
}

void AssetBrowserPanel::SetThumbnailSize(f32 size)
{
    if (size < 48.0f)
    {
        size = 48.0f;
    }
    else if (size > 128.0f)
    {
        size = 128.0f;
    }

    m_thumbnailSize = size;
}

bool AssetBrowserPanel::ConsumeCreatePrefabRequest(char* outDirectory, usize outDirectorySize)
{
    if (!m_requestCreatePrefab)
    {
        return false;
    }

    m_requestCreatePrefab = false;
    if (outDirectory != nullptr && outDirectorySize > 0)
    {
        const usize len = std::strlen(m_prefabRequestDirectory);
        const usize copyLen = (len < outDirectorySize - 1) ? len : (outDirectorySize - 1);
        std::memcpy(outDirectory, m_prefabRequestDirectory, copyLen);
        outDirectory[copyLen] = '\0';
    }
    return true;
}

bool AssetBrowserPanel::ConsumeImportAssetsRequest(char* outDirectory, usize outDirectorySize)
{
    if (!m_requestImportAssets)
    {
        return false;
    }

    m_requestImportAssets = false;
    if (outDirectory != nullptr && outDirectorySize > 0)
    {
        const usize len = std::strlen(m_importRequestDirectory);
        const usize copyLen = (len < outDirectorySize - 1) ? len : (outDirectorySize - 1);
        std::memcpy(outDirectory, m_importRequestDirectory, copyLen);
        outDirectory[copyLen] = '\0';
    }
    return true;
}

void AssetBrowserPanel::EnsurePreviewSystems(PanelDrawContext& ctx)
{
    EditorState& state = ctx.editorState;

    if (ctx.engineContext.renderer == nullptr)
    {
        return;
    }

    if (!m_iconManager.IsInitialized())
    {
        static_cast<void>(m_iconManager.Initialize(*ctx.engineContext.renderer, ctx.engineContext.projectRootPath));
    }

    m_previewRenderer.Configure(ctx.engineContext.renderer, m_assetDatabase, ctx.engineContext.projectRootPath);
    m_thumbnailMaterialResolver.Configure(
        m_assetDatabase,
        ctx.engineContext.assetRegistry,
        ctx.engineContext.assetLoader,
        ctx.engineContext.projectRootPath);
}

void AssetBrowserPanel::InvalidatePreviewCaches()
{
    m_textureThumbnailCache.clear();
    m_textureThumbnailCacheOverflowWarned = false;
    m_previewRenderer.InvalidateAll();
    m_thumbnailMaterialResolver.Reset();
}

void* AssetBrowserPanel::ResolveEntryPreviewTexture(const AssetBrowserEntry& entry,
                                                    PanelDrawContext& ctx)
{
    EditorState& state = ctx.editorState;

    if (entry.isDirectory)
    {
        return nullptr;
    }

    if (entry.assetType == Asset::GenaAssetType::Texture
        && ctx.engineContext.renderer != nullptr)
    {
        const u64 cacheKey = entry.assetId.IsValid()
            ? BuildAssetKey(entry.assetId)
            : BuildPathKey(entry.relativePath);

        const auto cached = m_textureThumbnailCache.find(cacheKey);
        if (cached != m_textureThumbnailCache.end())
        {
            if (cached->second.valid && cached->second.textureId != nullptr)
            {
                return cached->second.textureId;
            }
            return nullptr;
        }

        if (m_textureThumbnailCache.size() >= static_cast<usize>(kMaxTextureThumbnailCacheEntries))
        {
            if (!m_textureThumbnailCacheOverflowWarned)
            {
                GEN_LOG_WARN(kLogCategory,
                    "Asset Browser texture thumbnail cache reached capacity (%u). "
                    "Skipping additional thumbnail uploads to avoid ImGui descriptor exhaustion.",
                    kMaxTextureThumbnailCacheEntries);
                m_textureThumbnailCacheOverflowWarned = true;
            }
            return nullptr;
        }

        TextureThumbnailCacheEntry cacheEntry{};

        static_cast<void>(TryUploadImageThumbnailFromSource(
            entry,
            *ctx.engineContext.renderer,
            cacheEntry.textureId,
            cacheEntry.textureIndex));
        cacheEntry.valid = (cacheEntry.textureId != nullptr);

        if (entry.assetId.IsValid())
        {
            u32 textureIndex = 0;
            if (!cacheEntry.valid
                && m_thumbnailMaterialResolver.TryResolveTextureIndex(entry.assetId, *ctx.engineContext.renderer, textureIndex))
            {
                void* textureId = nullptr;
                if (ctx.engineContext.renderer->TryGetRuntimeTextureImGuiId(textureIndex, textureId) && textureId != nullptr)
                {
                    cacheEntry.textureId = textureId;
                    cacheEntry.textureIndex = textureIndex;
                    cacheEntry.valid = true;
                }
            }
        }

        m_textureThumbnailCache.emplace(cacheKey, cacheEntry);

        if (cacheEntry.valid)
        {
            return cacheEntry.textureId;
        }

        return nullptr;
    }

    if (entry.assetType == Asset::GenaAssetType::Material && entry.assetId.IsValid())
    {
        if (void* previewTexture = m_previewRenderer.GetMaterialPreviewTexture(entry.assetId))
        {
            return previewTexture;
        }
    }

    if (entry.assetType == Asset::GenaAssetType::Mesh && entry.assetId.IsValid())
    {
        if (void* previewTexture = m_previewRenderer.GetMeshPreviewTexture(entry.assetId))
        {
            return previewTexture;
        }
    }

    if (IsGmatSourceEntry(entry))
    {
        return m_previewRenderer.GetDefaultMaterialPreviewTexture();
    }

    return nullptr;
}

void* AssetBrowserPanel::ResolveEntryIconTexture(const AssetBrowserEntry& entry) const
{
    if (!m_iconManager.IsInitialized())
    {
        return nullptr;
    }

    return m_iconManager.GetIconTextureId(ResolveIconKind(entry));
}

EditorIconKind AssetBrowserPanel::ResolveIconKind(const AssetBrowserEntry& entry)
{
    if (entry.isDirectory)
    {
        return EditorIconKind::Folder;
    }

    if (IsAudioExtension(entry.extension))
    {
        return EditorIconKind::Audio;
    }

    if (EqualsIgnoreCase(entry.extension, ".lua"))
    {
        return EditorIconKind::Script;
    }

    if (entry.assetType == Asset::GenaAssetType::Animation)
    {
        return EditorIconKind::Animation;
    }

    if (entry.assetType == Asset::GenaAssetType::Animator)
    {
        return EditorIconKind::Animator;
    }

    if (entry.assetType == Asset::GenaAssetType::Mesh)
    {
        return EditorIconKind::Mesh;
    }

    if (entry.assetType == Asset::GenaAssetType::Scene
        || EqualsIgnoreCase(entry.extension, ".gscene")
        || EqualsIgnoreCase(entry.extension, ".genscene"))
    {
        return EditorIconKind::Scene;
    }

    return EditorIconKind::File;
}

void AssetBrowserPanel::ScanDirectory(StringView path)
{
    m_entryCount = 0;

    if (path.IsEmpty())
    {
        return;
    }

    char currentDirBuf[1024] = {};
    const usize pathLen = (path.Length() < sizeof(currentDirBuf) - 1)
                            ? path.Length()
                            : sizeof(currentDirBuf) - 1;
    std::memcpy(currentDirBuf, path.Data(), pathLen);
    currentDirBuf[pathLen] = '\0';

    const usize rootLen = std::strlen(m_assetRoot);
    if (rootLen == 0 || std::strncmp(currentDirBuf, m_assetRoot, rootLen) != 0)
    {
        return;
    }

    const char* rootName = m_assetRoot;
    for (const char* it = m_assetRoot; *it != '\0'; ++it)
    {
        if (*it == '/' || *it == '\\')
        {
            rootName = it + 1;
        }
    }

    if (rootName[0] == '\0')
    {
        return;
    }

    char dirPrefix[512] = {};
    const char* remainder = currentDirBuf + rootLen;
    while (*remainder == '/' || *remainder == '\\')
    {
        ++remainder;
    }

    if (*remainder != '\0')
    {
        std::snprintf(dirPrefix, sizeof(dirPrefix), "%s/%s", rootName, remainder);
    }
    else
    {
        std::snprintf(dirPrefix, sizeof(dirPrefix), "%s", rootName);
    }

    for (char* c = dirPrefix; *c != '\0'; ++c)
    {
        if (*c == '\\')
        {
            *c = '/';
        }
    }

#ifdef _WIN32
    // Physical listing for immediate feedback (new folders/files appear instantly).
    char searchPattern[1024] = {};
    std::snprintf(searchPattern, sizeof(searchPattern), "%s\\*", currentDirBuf);

    WIN32_FIND_DATAA findData = {};
    HANDLE findHandle = ::FindFirstFileA(searchPattern, &findData);
    if (findHandle != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (m_entryCount >= kMaxEntries)
            {
                break;
            }

            if (std::strcmp(findData.cFileName, ".") == 0 ||
                std::strcmp(findData.cFileName, "..") == 0)
            {
                continue;
            }

            if (findData.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN)
            {
                continue;
            }

            const bool isDirectory = (findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            const usize nameLen = std::strlen(findData.cFileName);

            if (isDirectory && IsInternalDirectoryName(findData.cFileName))
            {
                continue;
            }

            if (!isDirectory && IsHiddenArtifactFileName(findData.cFileName))
            {
                continue;
            }

            bool exists = false;
            for (u32 e = 0; e < m_entryCount; ++e)
            {
                if (std::strcmp(m_entries[e].name, findData.cFileName) == 0)
                {
                    exists = true;
                    break;
                }
            }
            if (exists)
            {
                continue;
            }

            AssetBrowserEntry& entry = m_entries[m_entryCount++];
            std::memset(&entry, 0, sizeof(AssetBrowserEntry));

            const usize nameCopy = (nameLen < sizeof(entry.name) - 1) ? nameLen : sizeof(entry.name) - 1;
            std::memcpy(entry.name, findData.cFileName, nameCopy);
            entry.name[nameCopy] = '\0';

            entry.isDirectory = isDirectory;
            std::snprintf(entry.relativePath, sizeof(entry.relativePath), "%s/%s", currentDirBuf, entry.name);
            for (char* c = entry.relativePath; *c != '\0'; ++c)
            {
                if (*c == '\\')
                {
                    *c = '/';
                }
            }

            if (!entry.isDirectory)
            {
                const char* dot = nullptr;
                for (const char* p = entry.name + nameLen; p > entry.name; --p)
                {
                    if (*(p - 1) == '.')
                    {
                        dot = p - 1;
                        break;
                    }
                }

                if (dot != nullptr)
                {
                    const usize extLen = nameLen - static_cast<usize>(dot - entry.name);
                    const usize extCopy = (extLen < sizeof(entry.extension) - 1)
                                            ? extLen
                                            : sizeof(entry.extension) - 1;
                    for (usize k = 0; k < extCopy; ++k)
                    {
                        char c = dot[k];
                        if (c >= 'A' && c <= 'Z') { c = static_cast<char>(c + 32); }
                        entry.extension[k] = c;
                    }
                    entry.extension[extCopy] = '\0';
                }

                entry.isGenaAsset   = EqualsIgnoreCase(entry.extension, ".gena");
                entry.isSourceAsset = IsSourceAssetExtension(entry.extension);
                entry.isInternalArtifact = IsInternalArtifactExtension(entry.extension) ||
                                           IsInternalArtifactPath(entry.relativePath);
                entry.assetType     = DetectTypeFromSourceExt(entry.extension);
                if (entry.isInternalArtifact)
                {
                    --m_entryCount;
                    continue;
                }

                if (entry.isGenaAsset)
                {
                    entry.assetType = Asset::GenaAssetType::Unknown;
                }

                if (m_assetDatabase != nullptr)
                {
                    char sourceRel[512] = {};
                    std::snprintf(sourceRel, sizeof(sourceRel), "%s/%s", dirPrefix, entry.name);
                    for (char* p = sourceRel; *p != '\0'; ++p)
                    {
                        if (*p == '\\') { *p = '/'; }
                    }

                    const Asset::AssetDescriptor* descriptor =
                        m_assetDatabase->FindBySourcePath(StringView(sourceRel));
                    if (descriptor != nullptr)
                    {
                        entry.assetId = descriptor->assetId;
                        std::snprintf(entry.runtimePath,
                                      sizeof(entry.runtimePath),
                                      "%s",
                                      descriptor->runtimePath);
                        if (descriptor->assetType != Asset::GenaAssetType::Unknown)
                        {
                            entry.assetType = descriptor->assetType;
                        }
                    }
                }
            }
        }
        while (::FindNextFileA(findHandle, &findData));

        ::FindClose(findHandle);
    }
#endif

    // Database augmentation: attach IDs/types and include descriptor-backed entries
    // that may not be visible through immediate filesystem enumeration.
    if (m_assetDatabase != nullptr)
    {
        static constexpr u32 kMaxQueriedDescriptors = kMaxEntries * 4;
        const Asset::AssetDescriptor* descriptors[kMaxQueriedDescriptors] = {};
        const u32 descriptorCount = m_assetDatabase->GetDescriptorsInDirectory(
            StringView(dirPrefix),
            descriptors,
            kMaxQueriedDescriptors);

        const usize dirPrefixLen = std::strlen(dirPrefix);
        const usize rootNameLen  = std::strlen(rootName);

        for (u32 i = 0; i < descriptorCount && m_entryCount < kMaxEntries; ++i)
        {
            const Asset::AssetDescriptor* desc = descriptors[i];
            if (desc == nullptr)
            {
                continue;
            }

            const char* sourcePath = desc->sourcePath;
            if (sourcePath == nullptr || std::strncmp(sourcePath, dirPrefix, dirPrefixLen) != 0)
            {
                continue;
            }

            if (IsInternalArtifactPath(sourcePath))
            {
                continue;
            }

            const char* sourceRelativeFromRoot = sourcePath + rootNameLen;
            if (*sourceRelativeFromRoot == '/' || *sourceRelativeFromRoot == '\\')
            {
                ++sourceRelativeFromRoot;
            }

            std::filesystem::path sourceAbsolutePath = std::filesystem::path(m_assetRoot);
            if (*sourceRelativeFromRoot != '\0')
            {
                sourceAbsolutePath /= sourceRelativeFromRoot;
            }

            std::error_code existsEc;
            if (!std::filesystem::exists(sourceAbsolutePath, existsEc) || existsEc)
            {
                continue;
            }

            const char* sub = sourcePath + dirPrefixLen;
            if (*sub == '/' || *sub == '\\')
            {
                ++sub;
            }
            if (*sub == '\0')
            {
                continue;
            }

            const char* slash = std::strchr(sub, '/');
            if (slash != nullptr)
            {
                const usize segLen = static_cast<usize>(slash - sub);
                if (segLen == 0)
                {
                    continue;
                }

                bool exists = false;
                for (u32 e = 0; e < m_entryCount; ++e)
                {
                    if (!m_entries[e].isDirectory)
                    {
                        continue;
                    }
                    if (std::strncmp(m_entries[e].name, sub, segLen) == 0 &&
                        m_entries[e].name[segLen] == '\0')
                    {
                        exists = true;
                        break;
                    }
                }

                if (exists || m_entryCount >= kMaxEntries)
                {
                    continue;
                }

                AssetBrowserEntry& entry = m_entries[m_entryCount++];
                std::memset(&entry, 0, sizeof(AssetBrowserEntry));

                const usize copyLen = (segLen < sizeof(entry.name) - 1) ? segLen : sizeof(entry.name) - 1;
                std::memcpy(entry.name, sub, copyLen);
                entry.name[copyLen] = '\0';

                entry.isDirectory = true;
                std::snprintf(entry.relativePath, sizeof(entry.relativePath), "%s/%s", currentDirBuf, entry.name);
                continue;
            }

            if (IsHiddenArtifactFileName(sub))
            {
                continue;
            }

            i32 existingIndex = -1;
            for (u32 e = 0; e < m_entryCount; ++e)
            {
                if (m_entries[e].isDirectory)
                {
                    continue;
                }
                if (std::strcmp(m_entries[e].name, sub) == 0)
                {
                    existingIndex = static_cast<i32>(e);
                    break;
                }
            }

            if (existingIndex >= 0)
            {
                AssetBrowserEntry& existing = m_entries[static_cast<u32>(existingIndex)];
                existing.assetId = desc->assetId;
                std::snprintf(existing.runtimePath,
                              sizeof(existing.runtimePath),
                              "%s",
                              desc->runtimePath);
                if (desc->assetType != Asset::GenaAssetType::Unknown)
                {
                    existing.assetType = desc->assetType;
                }
                continue;
            }

            if (m_entryCount >= kMaxEntries)
            {
                continue;
            }

            AssetBrowserEntry& entry = m_entries[m_entryCount++];
            std::memset(&entry, 0, sizeof(AssetBrowserEntry));

            const usize fileLen  = std::strlen(sub);
            const usize nameCopy = (fileLen < sizeof(entry.name) - 1) ? fileLen : sizeof(entry.name) - 1;
            std::memcpy(entry.name, sub, nameCopy);
            entry.name[nameCopy] = '\0';

            const char* relativeFromRoot = sourcePath + rootNameLen;
            if (*relativeFromRoot == '/' || *relativeFromRoot == '\\')
            {
                ++relativeFromRoot;
            }
            if (*relativeFromRoot != '\0')
            {
                std::snprintf(entry.relativePath, sizeof(entry.relativePath), "%s/%s", m_assetRoot, relativeFromRoot);
            }
            else
            {
                std::snprintf(entry.relativePath, sizeof(entry.relativePath), "%s/%s", currentDirBuf, entry.name);
            }

            for (char* c = entry.relativePath; *c != '\0'; ++c)
            {
                if (*c == '\\')
                {
                    *c = '/';
                }
            }

            const char* dot = nullptr;
            for (const char* p = entry.name + fileLen; p > entry.name; --p)
            {
                if (*(p - 1) == '.')
                {
                    dot = p - 1;
                    break;
                }
            }

            if (dot != nullptr)
            {
                const usize extLen = fileLen - static_cast<usize>(dot - entry.name);
                const usize extCopy = (extLen < sizeof(entry.extension) - 1) ? extLen : sizeof(entry.extension) - 1;
                for (usize k = 0; k < extCopy; ++k)
                {
                    char c = dot[k];
                    if (c >= 'A' && c <= 'Z') { c = static_cast<char>(c + 32); }
                    entry.extension[k] = c;
                }
                entry.extension[extCopy] = '\0';
            }

            entry.assetId       = desc->assetId;
            std::snprintf(entry.runtimePath,
                          sizeof(entry.runtimePath),
                          "%s",
                          desc->runtimePath);
            entry.isDirectory   = false;
            entry.isGenaAsset   = EqualsIgnoreCase(entry.extension, ".gena");
            entry.isSourceAsset = IsSourceAssetExtension(entry.extension);
            entry.isInternalArtifact = IsInternalArtifactExtension(entry.extension) ||
                                       IsInternalArtifactPath(entry.relativePath) ||
                                       IsInternalArtifactPath(desc->runtimePath);

            if (entry.isInternalArtifact)
            {
                --m_entryCount;
                continue;
            }

            entry.assetType     = (desc->assetType != Asset::GenaAssetType::Unknown)
                                    ? desc->assetType
                                    : DetectTypeFromSourceExt(entry.extension);

            if (entry.isGenaAsset && desc->assetType == Asset::GenaAssetType::Unknown)
            {
                entry.assetType = Asset::GenaAssetType::Unknown;
            }
        }
    }

    for (u32 i = 0; i < m_entryCount; ++i)
    {
        for (u32 j = i + 1; j < m_entryCount; ++j)
        {
            bool swap = false;

            if (m_entries[i].isDirectory && !m_entries[j].isDirectory)
            {
                swap = false;
            }
            else if (!m_entries[i].isDirectory && m_entries[j].isDirectory)
            {
                swap = true;
            }
            else if (std::strcmp(m_entries[i].name, m_entries[j].name) > 0)
            {
                swap = true;
            }

            if (swap)
            {
                AssetBrowserEntry temp = m_entries[i];
                m_entries[i] = m_entries[j];
                m_entries[j] = temp;
            }
        }
    }

    std::memset(m_selectedEntries, 0, sizeof(m_selectedEntries));
    m_selectedEntryCount = 0;

    if (m_selectedPath[0] != '\0')
    {
        for (u32 i = 0; i < m_entryCount; ++i)
        {
            if (std::strcmp(m_entries[i].relativePath, m_selectedPath) == 0)
            {
                m_selectedEntries[i] = true;
                m_selectedEntryCount = 1;
                break;
            }
        }

        if (m_selectedEntryCount == 0)
        {
            m_selectedPath[0] = '\0';
        }
    }
}

bool AssetBrowserPanel::HandleDirectoryDropTarget(const char* destinationDirectory,
                                                  Asset::AssetImporter* importer)
{
    if (destinationDirectory == nullptr || destinationDirectory[0] == '\0')
    {
        return false;
    }

    bool moved = false;
    if (!ImGui::BeginDragDropTarget())
    {
        return false;
    }

    if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(
            kAssetDragDropPayloadType,
            ImGuiDragDropFlags_AcceptBeforeDelivery))
    {
        if (payload->DataSize == sizeof(AssetDragDropPayload))
        {
            const auto* dropped = static_cast<const AssetDragDropPayload*>(payload->Data);
            const char* sourcePath = nullptr;
            if (dropped->sourcePath[0] != '\0')
            {
                sourcePath = dropped->sourcePath;
            }
            else if (dropped->runtimePath[0] != '\0')
            {
                // Compatibility fallback for payloads authored before sourcePath existed.
                sourcePath = dropped->runtimePath;
            }

            if (sourcePath != nullptr && payload->IsDelivery())
            {
                moved = TryMoveDraggedSelectionToDirectory(sourcePath, destinationDirectory, importer);
            }
        }
    }

    ImGui::EndDragDropTarget();
    return moved;
}

bool AssetBrowserPanel::TryMoveEntryToDirectory(const char* sourcePath,
                                                const char* destinationDirectory,
                                                Asset::AssetImporter* importer)
{
    if (sourcePath == nullptr || sourcePath[0] == '\0' ||
        destinationDirectory == nullptr || destinationDirectory[0] == '\0')
    {
        return false;
    }

    char sourcePathNorm[1024] = {};
    char destinationDirNorm[1024] = {};
    std::snprintf(sourcePathNorm, sizeof(sourcePathNorm), "%s", sourcePath);
    std::snprintf(destinationDirNorm, sizeof(destinationDirNorm), "%s", destinationDirectory);
    NormalizePathSlashes(sourcePathNorm);
    NormalizePathSlashes(destinationDirNorm);

    if (!IsPathPrefix(sourcePathNorm, m_assetRoot) ||
        !IsPathPrefix(destinationDirNorm, m_assetRoot))
    {
        return false;
    }

    std::error_code ec;
    const std::filesystem::path source(sourcePathNorm);
    const std::filesystem::path destinationDir(destinationDirNorm);
    if (!std::filesystem::exists(source, ec) || ec)
    {
        return false;
    }

    ec.clear();
    if (!std::filesystem::is_directory(destinationDir, ec) || ec)
    {
        return false;
    }

    std::string sourceParent = source.parent_path().string();
    NormalizeSlashes(sourceParent);
    if (EqualsIgnoreCase(sourceParent.c_str(), destinationDirNorm))
    {
        return false;
    }

    std::string sourcePathString = source.string();
    NormalizeSlashes(sourcePathString);

    ec.clear();
    if (std::filesystem::is_directory(source, ec) && !ec)
    {
        if (IsPathPrefix(destinationDirNorm, sourcePathString.c_str()))
        {
            return false;
        }
    }

    std::filesystem::path destinationPath = destinationDir / source.filename();
    std::string destinationPathString = destinationPath.string();
    NormalizeSlashes(destinationPathString);

    if (EqualsIgnoreCase(sourcePathString.c_str(), destinationPathString.c_str()))
    {
        return false;
    }

    ec.clear();
    if (std::filesystem::exists(destinationPath, ec) && !ec)
    {
        GEN_LOG_WARN(kLogCategory,
                     "[AssetBrowser] Move rejected: destination already exists '%s'",
                     destinationPathString.c_str());
        return false;
    }

    ec.clear();
    std::filesystem::rename(source, destinationPath, ec);
    if (ec)
    {
        GEN_LOG_WARN(kLogCategory,
                     "[AssetBrowser] Move failed: %s -> %s",
                     sourcePathString.c_str(),
                     destinationPathString.c_str());
        return false;
    }

    RemapPathPrefix(m_currentDir, sizeof(m_currentDir), sourcePathString.c_str(), destinationPathString.c_str());
    RemapSelectionPathPrefix(sourcePathString.c_str(), destinationPathString.c_str());
    RemapPathPrefix(m_dragPath, sizeof(m_dragPath), sourcePathString.c_str(), destinationPathString.c_str());

    m_isDragging = false;
    QueueReimportForRenamedPath(destinationPath, importer);
    m_needsRefresh = true;

    GEN_LOG_INFO(kLogCategory,
                 "[AssetBrowser] Moved: %s -> %s",
                 sourcePathString.c_str(),
                 destinationPathString.c_str());
    return true;
}

void AssetBrowserPanel::DrawDirectoryTree(StringView rootPath, Asset::AssetImporter* importer)
{
    if (rootPath.IsEmpty())
    {
        return;
    }

    // Extract directory name from the root path.
    const char* displayName = "Assets";
    usize rootLen = rootPath.Length();
    for (usize i = rootLen; i > 0; --i)
    {
        char c = rootPath[i - 1];
        if (c == '/' || c == '\\')
        {
            if (i < rootLen)
            {
                displayName = rootPath.Data() + i;
            }
            break;
        }
    }

    DrawDirectoryTreeNode(rootPath, StringView(displayName), importer);
}

void AssetBrowserPanel::DrawDirectoryTreeNode(StringView dirPath,
                                              StringView displayName,
                                              Asset::AssetImporter* importer)
{
    char pathBuf[1024] = {};
    const usize pathLen = (dirPath.Length() < sizeof(pathBuf) - 1) ? dirPath.Length() : sizeof(pathBuf) - 1;
    std::memcpy(pathBuf, dirPath.Data(), pathLen);
    pathBuf[pathLen] = '\0';

    char nameBuf[256] = {};
    const usize nameLen = (displayName.Length() < sizeof(nameBuf) - 1) ? displayName.Length() : sizeof(nameBuf) - 1;
    std::memcpy(nameBuf, displayName.Data(), nameLen);
    nameBuf[nameLen] = '\0';

    bool isCurrentDir = (std::strcmp(pathBuf, m_currentDir) == 0);

    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_OpenOnArrow;
    if (isCurrentDir)
    {
        flags |= ImGuiTreeNodeFlags_Selected;
    }

    // Check if this directory has subdirectories.
    bool hasSubdirs = false;
#ifdef _WIN32
    char searchPattern[1024] = {};
    std::snprintf(searchPattern, sizeof(searchPattern), "%s\\*", pathBuf);

    WIN32_FIND_DATAA findData = {};
    HANDLE findHandle = ::FindFirstFileA(searchPattern, &findData);
    if (findHandle != INVALID_HANDLE_VALUE)
    {
        do
        {
            if ((findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
                std::strcmp(findData.cFileName, ".") != 0 &&
                std::strcmp(findData.cFileName, "..") != 0 &&
                !(findData.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN))
            {
                hasSubdirs = true;
                break;
            }
        } while (::FindNextFileA(findHandle, &findData));
        ::FindClose(findHandle);
    }
#endif

    if (!hasSubdirs)
    {
        flags |= ImGuiTreeNodeFlags_Leaf;
    }

    bool nodeOpen = ImGui::TreeNodeEx(nameBuf, flags);

    if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
    {
        std::memcpy(m_currentDir, pathBuf, pathLen);
        m_currentDir[pathLen] = '\0';
        m_needsRefresh = true;
    }

    HandleDirectoryDropTarget(pathBuf, importer);

    if (nodeOpen)
    {
#ifdef _WIN32
        // Draw child directories.
        HANDLE findHandle2 = ::FindFirstFileA(searchPattern, &findData);
        if (findHandle2 != INVALID_HANDLE_VALUE)
        {
            do
            {
                if ((findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
                    std::strcmp(findData.cFileName, ".") != 0 &&
                    std::strcmp(findData.cFileName, "..") != 0 &&
                    !(findData.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN))
                {
                    char childPath[1024] = {};
                    std::snprintf(childPath, sizeof(childPath), "%s/%s", pathBuf, findData.cFileName);
                    DrawDirectoryTreeNode(StringView(childPath), StringView(findData.cFileName), importer);
                }
            } while (::FindNextFileA(findHandle2, &findData));
            ::FindClose(findHandle2);
        }
#endif

        ImGui::TreePop();
    }
}

void AssetBrowserPanel::DrawContentArea(PanelDrawContext& ctx, Asset::AssetImporter* importer)
{
    EditorState& state = ctx.editorState;

    if (m_entryCount == 0)
    {
        ImGui::TextDisabled("(empty directory)");
        return;
    }

    if (m_showListView)
    {
        // ── List view ───────────────────────────────────────────────────
        for (u32 i = 0; i < m_entryCount; ++i)
        {
            const auto& entry = m_entries[i];
            if (entry.isInternalArtifact || entry.isGenaAsset)
            {
                continue;
            }
            if (!MatchesFilter(entry.name, m_searchFilter))
            {
                continue;
            }

            DrawAssetEntry(entry, ctx, importer);
        }
    }
    else
    {
        // ── Grid view ───────────────────────────────────────────────────
        const f32 cardWidth = m_thumbnailSize + 32.0f;
        const f32 cellSize = cardWidth + 12.0f;
        const f32 panelWidth = ImGui::GetContentRegionAvail().x;
        u32 columns = static_cast<u32>(panelWidth / cellSize);
        if (columns < 1)
        {
            columns = 1;
        }

        u32 col = 0;
        for (u32 i = 0; i < m_entryCount; ++i)
        {
            const auto& entry = m_entries[i];
            if (entry.isInternalArtifact || entry.isGenaAsset)
            {
                continue;
            }
            if (!MatchesFilter(entry.name, m_searchFilter))
            {
                continue;
            }

            if (col > 0)
            {
                ImGui::SameLine();
            }

            ImGui::PushID(static_cast<int>(i));

            ImGui::BeginGroup();

            const f32 titleFontSize = ImGui::GetFontSize() * 1.0f;
            const f32 footerFontSize = ImGui::GetFontSize() * 0.90f;
            const f32 cardRounding = 5.0f;
            const f32 innerPadding = (m_thumbnailSize < 64.0f) ? 6.0f : 8.0f;
            const f32 titleWrapWidth = cardWidth - (innerPadding * 2.0f);
            const f32 titleGap = 5.0f;
            const f32 previewTopOffset = 3.0f;
            // Tweak these when adjusting Asset Browser card icon sizing/alignment.
            const f32 previewMediaScale = 0.92f;
            const f32 iconMediaScale = 1.18f;
            const f32 glyphIconScale = 0.38f;

            ImFont* font = ImGui::GetFont();
            char titleLabel[192] = {};
            char footerLabel[64] = {};
            char footerLabelEllipsized[64] = {};
            BuildGridCardTitleLabel(entry, titleLabel, sizeof(titleLabel));
            BuildGridCardFooterLabel(entry, footerLabel, sizeof(footerLabel));
            BuildEllipsizedLabel(footerLabel,
                                 titleWrapWidth,
                                 footerFontSize,
                                 footerLabelEllipsized,
                                 sizeof(footerLabelEllipsized));

            const bool hasFooterLabel = !entry.isDirectory;
            const f32 titleLineHeight = font->CalcTextSizeA(titleFontSize,
                                                            10000.0f,
                                                            0.0f,
                                                            "Ag").y;
            const f32 maxTitleLines = 4.0f;
            const f32 titleBlockHeight = titleLineHeight * maxTitleLines;
            const ImVec2 footerTextSize = font->CalcTextSizeA(footerFontSize,
                                                              10000.0f,
                                                              0.0f,
                                                              footerLabelEllipsized);
            const f32 footerHeight = hasFooterLabel
                ? (footerTextSize.y + (innerPadding * 1.0f))
                : 0.0f;
            const f32 footerGap = hasFooterLabel ? 4.0f : 0.0f;
            const f32 previewHeight = m_thumbnailSize + (innerPadding * 0.75f);
            const f32 cardHeight = (innerPadding * 2.0f)
                + previewHeight
                + titleGap
                + titleBlockHeight
                + footerGap
                + footerHeight;
            const ImVec2 cardSize(cardWidth, cardHeight);
            const ImVec2 cardMin = ImGui::GetCursorScreenPos();
            const ImVec2 cardMax(cardMin.x + cardSize.x, cardMin.y + cardSize.y);
            const ImVec2 footerMin(cardMin.x, cardMax.y - footerHeight);

            ImGui::InvisibleButton("##Card", cardSize);

            void* previewTexture = ResolveEntryPreviewTexture(entry, ctx);
            const bool isSelected = IsPathSelected(entry.relativePath);
            const bool hovered = ImGui::IsItemHovered();
            const bool pressed = ImGui::IsItemClicked(ImGuiMouseButton_Left);
            if (pressed)
            {
                const bool ctrlHeld = ImGui::GetIO().KeyCtrl;
                HandleEntryPressed(entry, ctrlHeld);
            }
            const bool cardDoubleClicked = hovered && ImGui::IsMouseDoubleClicked(0);

            ImDrawList* drawList = ImGui::GetWindowDrawList();
            const ImGuiStyle& style = ImGui::GetStyle();
            const ImVec4 baseCardColor = LerpColor(
                style.Colors[ImGuiCol_FrameBg],
                style.Colors[ImGuiCol_Header],
                isSelected ? 0.46f : (hovered ? 0.86f : 0.12f));
            const ImVec4 footerColor = LerpColor(baseCardColor, style.Colors[ImGuiCol_WindowBg], 0.22f);
            const ImVec4 previewSlotColor = LerpColor(style.Colors[ImGuiCol_FrameBg], style.Colors[ImGuiCol_WindowBg], 0.22f);
            const ImVec4 borderColorVec = isSelected
                ? ImVec4(0.78f, 0.84f, 0.98f, 1.0f)
                : LerpColor(style.Colors[ImGuiCol_Border], style.Colors[ImGuiCol_TextDisabled], hovered ? 0.10f : 0.35f);

            drawList->AddRectFilled(cardMin, cardMax, ImGui::GetColorU32(baseCardColor), cardRounding);
            if (hasFooterLabel)
            {
                drawList->AddRectFilled(
                    footerMin,
                    cardMax,
                    ImGui::GetColorU32(footerColor),
                    cardRounding,
                    ImDrawFlags_RoundCornersBottom);
            }
            if (!entry.isDirectory)
            {
                drawList->AddRect(
                    cardMin,
                    cardMax,
                    ImGui::GetColorU32(borderColorVec),
                    cardRounding,
                    0,
                    isSelected ? 2.0f : 1.0f);
            }

            const ImVec2 previewFrameMin(cardMin.x + innerPadding, cardMin.y + innerPadding);
            const ImVec2 titleBlockMin(cardMin.x + innerPadding,
                                       cardMax.y - innerPadding - footerHeight - footerGap - titleBlockHeight);
            const ImVec2 titleBlockMax(cardMax.x - innerPadding,
                                       titleBlockMin.y + titleBlockHeight);
            const ImVec2 previewFrameMax(cardMax.x - innerPadding, titleBlockMin.y - titleGap);
            drawList->AddRectFilled(
                previewFrameMin,
                previewFrameMax,
                ImGui::GetColorU32(previewSlotColor),
                cardRounding - 3.0f,
                ImDrawFlags_RoundCornersTop);

            const ImVec2 previewVisualMin(previewFrameMin.x, previewFrameMin.y + previewTopOffset);
            const ImVec2 previewVisualMax(previewFrameMax.x, previewFrameMax.y);

            const f32 previewVisualWidth = previewVisualMax.x - previewVisualMin.x;
            const f32 previewVisualHeight = previewVisualMax.y - previewVisualMin.y;
            f32 previewSize = previewVisualWidth;
            if (previewVisualHeight < previewSize)
            {
                previewSize = previewVisualHeight;
            }
            const f32 renderedPreviewSize = previewSize * previewMediaScale;
            f32 renderedIconSize = renderedPreviewSize * iconMediaScale;
            if (renderedIconSize > previewVisualWidth)
            {
                renderedIconSize = previewVisualWidth;
            }
            if (renderedIconSize > previewVisualHeight)
            {
                renderedIconSize = previewVisualHeight;
            }
            const ImVec2 previewMin(
                previewVisualMin.x + ((previewVisualWidth - renderedPreviewSize) * 0.5f),
                previewVisualMin.y + ((previewVisualHeight - renderedPreviewSize) * 0.5f));
            const ImVec2 previewMax(previewMin.x + renderedPreviewSize, previewMin.y + renderedPreviewSize);
            const ImVec2 iconPreviewMin(
                previewVisualMin.x + ((previewVisualWidth - renderedIconSize) * 0.5f),
                previewVisualMin.y + ((previewVisualHeight - renderedIconSize) * 0.5f));
            const ImVec2 iconPreviewMax(iconPreviewMin.x + renderedIconSize, iconPreviewMin.y + renderedIconSize);

            if (previewTexture != nullptr)
            {
                drawList->AddImageRounded(
                    reinterpret_cast<ImTextureID>(previewTexture),
                    previewMin,
                    previewMax,
                    ImVec2(0.0f, 0.0f),
                    ImVec2(1.0f, 1.0f),
                    IM_COL32_WHITE,
                    8.0f);
            }
            else
            {
                void* iconTexture = ResolveEntryIconTexture(entry);
                if (iconTexture != nullptr)
                {
                    drawList->AddImageRounded(
                        reinterpret_cast<ImTextureID>(iconTexture),
                        iconPreviewMin,
                        iconPreviewMax,
                        ImVec2(0.0f, 0.0f),
                        ImVec2(1.0f, 1.0f),
                        IM_COL32_WHITE,
                        8.0f);
                }
                else
                {
                    const char* icon = GetEntryFontAwesomeIcon(entry);
                    const f32 glyphSize = renderedIconSize * glyphIconScale;
                    const ImVec2 glyphTextSize = font->CalcTextSizeA(glyphSize, 1000.0f, 0.0f, icon);
                    const ImVec2 glyphPos(
                        iconPreviewMin.x + ((renderedIconSize - glyphTextSize.x) * 0.5f),
                        iconPreviewMin.y + ((renderedIconSize - glyphTextSize.y) * 0.5f));
                    const u32 glyphColor = entry.isDirectory
                        ? IM_COL32(255, 209, 102, 255)
                        : GetAssetTypeColor(entry.assetType);
                    drawList->AddText(font, glyphSize, glyphPos, glyphColor, icon);
                }
            }

            DrawEntryContextMenu(entry, importer);

            // Drag source for asset browser internal move operations plus logical asset consumers.
            if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID))
            {
                if (!IsPathSelected(entry.relativePath))
                {
                    SelectSinglePath(entry.relativePath);
                }

                AssetDragDropPayload payload{};
                BuildAssetEntryDragDropPayload(entry, payload);

                ImGui::SetDragDropPayload(kAssetDragDropPayloadType,
                                          &payload,
                                          sizeof(payload));
                ImGui::Text("%s", entry.name);
                if (entry.isDirectory)
                {
                    ImGui::TextUnformatted("Type: Folder");
                }
                else if (CanPublishLogicalAssetPayload(entry))
                {
                    ImGui::Text("Type: %s", GetLogicalAssetTypeLabel(entry.assetType));
                }
                else
                {
                    ImGui::TextUnformatted("Type: File");
                }

                ImGui::EndDragDropSource();

                std::memcpy(m_dragPath, entry.relativePath, std::strlen(entry.relativePath) + 1);
                m_isDragging = true;
            }

            if (entry.isDirectory)
            {
                HandleDirectoryDropTarget(entry.relativePath, importer);
            }

            // Tooltip on hover.
            if (hovered)
            {
                ImGui::BeginTooltip();
                ImGui::Text("Name: %s", entry.name);
                ImGui::Text("Path: %s", entry.relativePath);
                if (!entry.isDirectory)
                {
                    if (entry.isSourceAsset)
                    {
                        ImGui::Text("Logical: %s", GetLogicalAssetTypeLabel(entry.assetType));
                        ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "Source Asset (importable)");
                    }
                    else
                    {
                        ImGui::Text("Type: %s", entry.extension);
                    }
                }
                ImGui::EndTooltip();
            }

            const ImVec2 titleTextPos(titleBlockMin.x, titleBlockMin.y);
            const ImVec2 footerTextPos(cardMin.x + innerPadding,
                                       cardMax.y - innerPadding - footerTextSize.y);
            const ImVec4 titleTextColor = isSelected
                ? style.Colors[ImGuiCol_Text]
                : LerpColor(style.Colors[ImGuiCol_Text], style.Colors[ImGuiCol_TextDisabled], 0.08f);
            const ImVec4 footerTextColor = isSelected
                ? LerpColor(style.Colors[ImGuiCol_Text], style.Colors[ImGuiCol_TextDisabled], 0.38f)
                : LerpColor(style.Colors[ImGuiCol_Text], style.Colors[ImGuiCol_TextDisabled], 0.54f);
            drawList->PushClipRect(titleBlockMin, titleBlockMax, true);
            drawList->AddText(font,
                              titleFontSize,
                              titleTextPos,
                              ImGui::GetColorU32(titleTextColor),
                              titleLabel,
                              nullptr,
                              titleWrapWidth);
            drawList->PopClipRect();
            if (hasFooterLabel)
            {
                drawList->AddText(font,
                                  footerFontSize,
                                  footerTextPos,
                                  ImGui::GetColorU32(footerTextColor),
                                  footerLabelEllipsized);
            }

            if (cardDoubleClicked)
            {
                HandleEntryDoubleClicked(entry);
            }
            ImGui::EndGroup();

            ImGui::PopID();

            ++col;
            if (col >= columns)
            {
                col = 0;
            }
        }
    }
}

void AssetBrowserPanel::DrawAssetEntry(
    const AssetBrowserEntry& entry,
    PanelDrawContext& ctx,
    Asset::AssetImporter* importer)
{
    EditorState& state = ctx.editorState;

    ImGui::PushID(entry.relativePath);

    // List view mode: icon/preview + single line label.
    bool isSelected = IsPathSelected(entry.relativePath);

    char displayName[256] = {};
    BuildLogicalDisplayName(entry, displayName, sizeof(displayName));

    void* previewTexture = ResolveEntryPreviewTexture(entry, ctx);
    if (previewTexture != nullptr)
    {
        ImGui::Image(reinterpret_cast<ImTextureID>(previewTexture), ImVec2(18.0f, 18.0f));
    }
    else
    {
        void* iconTexture = ResolveEntryIconTexture(entry);
        if (iconTexture != nullptr)
        {
            ImGui::Image(reinterpret_cast<ImTextureID>(iconTexture), ImVec2(18.0f, 18.0f));
        }
        else
        {
            ImGui::TextUnformatted(GetEntryFontAwesomeIcon(entry));
        }
    }
    const bool iconDoubleClicked = ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0);
    ImGui::SameLine();

    if (ImGui::Selectable(displayName,
                          isSelected,
                          ImGuiSelectableFlags_AllowDoubleClick))
    {
        const bool ctrlHeld = ImGui::GetIO().KeyCtrl;
        HandleEntryPressed(entry, ctrlHeld);
    }

    if (iconDoubleClicked || (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)))
    {
        HandleEntryDoubleClicked(entry);
    }

    // Drag source for asset browser internal move operations plus logical asset consumers.
    if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID))
    {
        if (!IsPathSelected(entry.relativePath))
        {
            SelectSinglePath(entry.relativePath);
        }

        AssetDragDropPayload payload{};
        BuildAssetEntryDragDropPayload(entry, payload);

        ImGui::SetDragDropPayload(kAssetDragDropPayloadType,
                                  &payload,
                                  sizeof(payload));
        ImGui::Text("%s", entry.name);
        if (entry.isDirectory)
        {
            ImGui::TextUnformatted("Type: Folder");
        }
        else if (CanPublishLogicalAssetPayload(entry))
        {
            ImGui::Text("Type: %s", GetLogicalAssetTypeLabel(entry.assetType));
        }
        else
        {
            ImGui::TextUnformatted("Type: File");
        }

        ImGui::EndDragDropSource();

        std::memcpy(m_dragPath, entry.relativePath, std::strlen(entry.relativePath) + 1);
        m_isDragging = true;
    }

    if (entry.isDirectory)
    {
        HandleDirectoryDropTarget(entry.relativePath, importer);
    }

    DrawEntryContextMenu(entry, importer);

    ImGui::PopID();
}

void AssetBrowserPanel::DrawBreadcrumbs()
{
    const usize rootLen = std::strlen(m_assetRoot);
    const usize currentLen = std::strlen(m_currentDir);

    if (currentLen < rootLen)
    {
        ImGui::Text("Assets");
        return;
    }

    // Build breadcrumb segments.
    ImGui::Text("Assets");

    if (currentLen > rootLen)
    {
        const char* remainder = m_currentDir + rootLen;
        if (*remainder == '/' || *remainder == '\\')
        {
            ++remainder;
        }

        char segment[256] = {};
        u32 segStart = 0;
        const usize remLen = std::strlen(remainder);

        for (usize i = 0; i <= remLen; ++i)
        {
            if (i == remLen || remainder[i] == '/' || remainder[i] == '\\')
            {
                const usize segLen = i - segStart;
                if (segLen > 0 && segLen < sizeof(segment))
                {
                    std::memcpy(segment, remainder + segStart, segLen);
                    segment[segLen] = '\0';

                    ImGui::SameLine();
                    ImGui::TextDisabled(">");
                    ImGui::SameLine();

                    // Build the full path up to this segment for clicking.
                    char segPath[1024] = {};
                    std::snprintf(segPath, sizeof(segPath), "%.*s",
                                  static_cast<int>(rootLen + 1 + i),
                                  m_currentDir);

                    if (ImGui::SmallButton(segment))
                    {
                        const usize spLen = std::strlen(segPath);
                        std::memcpy(m_currentDir, segPath, spLen);
                        m_currentDir[spLen] = '\0';
                        m_needsRefresh = true;
                    }
                }
                segStart = static_cast<u32>(i + 1);
            }
        }
    }
}

void AssetBrowserPanel::DrawContextMenu(PanelDrawContext& ctx, Asset::AssetImporter* importer)
{
    EditorState& state = ctx.editorState;

    if (ImGui::BeginPopupContextWindow("AssetBrowserContext", ImGuiPopupFlags_NoOpenOverItems | ImGuiPopupFlags_MouseButtonRight))
    {
        if (ImGui::MenuItem("Refresh"))
        {
            m_needsRefresh = true;
        }

        if (ImGui::BeginMenu("Create"))
        {
            if (ImGui::MenuItem("Folder"))
            {
                char newDir[1024] = {};
                std::snprintf(newDir, sizeof(newDir), "%s/NewFolder", m_currentDir);
                (void)Platform::CreateDirectory(StringView(newDir));
                m_needsRefresh = true;
            }

            if (ImGui::MenuItem("Material"))
            {
                if (CreateMaterialSourceAsset(m_currentDir, importer))
                {
                    m_needsRefresh = true;
                }
            }

            if (ImGui::MenuItem("Animator"))
            {
                if (CreateAnimatorSourceAsset(m_currentDir, importer))
                {
                    m_needsRefresh = true;
                }
            }

            if (ImGui::MenuItem("Flow Graph"))
            {
                if (CreateFlowGraphSourceAsset(m_currentDir))
                {
                    m_needsRefresh = true;
                }
            }

            const bool canCreatePrefab = state.HasSelection();
            if (!canCreatePrefab)
            {
                ImGui::BeginDisabled();
            }
            if (ImGui::MenuItem("Prefab From Selection"))
            {
                std::snprintf(m_prefabRequestDirectory, sizeof(m_prefabRequestDirectory), "%s", m_currentDir);
                m_requestCreatePrefab = true;
            }
            if (!canCreatePrefab)
            {
                ImGui::EndDisabled();
            }

            ImGui::EndMenu();
        }

        if (importer != nullptr)
        {
            ImGui::Separator();
            if (ImGui::MenuItem("Import Assets..."))
            {
                std::snprintf(m_importRequestDirectory, sizeof(m_importRequestDirectory), "%s", m_currentDir);
                m_requestImportAssets = true;
            }
            if (ImGui::MenuItem("Import All Source Assets"))
            {
                // Queue reimport for all source assets in the current directory.
                for (u32 i = 0; i < m_entryCount; ++i)
                {
                    const auto& entry = m_entries[i];
                    if (entry.isSourceAsset)
                    {
                        (void)importer->RequestReimport(
                            StringView(entry.relativePath),
                            StringView(),
                            Asset::GenaAssetType::Unknown);
                    }
                }
            }
        }

        ImGui::EndPopup();
    }
}

void AssetBrowserPanel::DrawRenamePopup(Asset::AssetImporter* importer)
{
    if (m_openRenamePopup)
    {
        ImGui::OpenPopup("Rename Asset");
        m_openRenamePopup = false;
    }

    if (!ImGui::BeginPopupModal("Rename Asset", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        return;
    }

    ImGui::TextUnformatted("Rename file or folder:");
    ImGui::SetNextItemWidth(340.0f);
    ImGui::InputText("New Name", m_renameNewName, sizeof(m_renameNewName));

    const bool hasName = (m_renameNewName[0] != '\0');
    if (!hasName)
    {
        ImGui::BeginDisabled();
    }
    if (ImGui::Button("Rename"))
    {
        std::filesystem::path oldPath(m_renameSourcePath);
        std::filesystem::path newPath = oldPath.parent_path() / m_renameNewName;

        std::error_code ec;
        std::filesystem::rename(oldPath, newPath, ec);
        if (ec)
        {
            GEN_LOG_WARN(kLogCategory,
                         "[AssetBrowser] Rename failed: %s -> %s",
                         oldPath.string().c_str(),
                         newPath.string().c_str());
        }
        else
        {
            std::string oldNorm = oldPath.string();
            std::string newNorm = newPath.string();
            NormalizeSlashes(oldNorm);
            NormalizeSlashes(newNorm);

            RemapPathPrefix(m_currentDir, sizeof(m_currentDir), oldNorm.c_str(), newNorm.c_str());
            RemapSelectionPathPrefix(oldNorm.c_str(), newNorm.c_str());
            RemapPathPrefix(m_dragPath, sizeof(m_dragPath), oldNorm.c_str(), newNorm.c_str());

            QueueReimportForRenamedPath(newPath, importer);

            m_needsRefresh = true;
            ImGui::CloseCurrentPopup();
        }
    }
    if (!hasName)
    {
        ImGui::EndDisabled();
    }

    ImGui::SameLine();
    if (ImGui::Button("Cancel"))
    {
        ImGui::CloseCurrentPopup();
    }

    ImGui::EndPopup();
}

const char* AssetBrowserPanel::GetAssetTypeIcon(Asset::GenaAssetType type)
{
    switch (type)
    {
        case Asset::GenaAssetType::Mesh:     return ICON_FA_CUBE;
        case Asset::GenaAssetType::Texture:  return ICON_FA_FILE_IMAGE;
        case Asset::GenaAssetType::Shader:   return ICON_FA_FILE_CODE;
        case Asset::GenaAssetType::Material: return ICON_FA_LAYER_GROUP;
        case Asset::GenaAssetType::Scene:    return ICON_FA_FILE_LINES;
        case Asset::GenaAssetType::Animation:return ICON_FA_PLAY;
        case Asset::GenaAssetType::Skeleton: return ICON_FA_CIRCLE;
        case Asset::GenaAssetType::Animator: return ICON_FA_GEAR;
        default:                             return ICON_FA_FILE;
    }
}

u32 AssetBrowserPanel::GetAssetTypeColor(Asset::GenaAssetType type)
{
    switch (type)
    {
        case Asset::GenaAssetType::Mesh:     return IM_COL32(100, 180, 255, 180);
        case Asset::GenaAssetType::Texture:  return IM_COL32(100, 220, 100, 180);
        case Asset::GenaAssetType::Shader:   return IM_COL32(220, 100, 220, 180);
        case Asset::GenaAssetType::Material: return IM_COL32(220, 180, 100, 180);
        case Asset::GenaAssetType::Scene:    return IM_COL32(220, 220, 100, 180);
        case Asset::GenaAssetType::Animation:return IM_COL32(255, 150, 120, 180);
        case Asset::GenaAssetType::Skeleton: return IM_COL32(180, 180, 255, 180);
        case Asset::GenaAssetType::Animator: return IM_COL32(170, 200, 255, 180);
        default:                             return IM_COL32(150, 150, 150, 180);
    }
}

} // namespace Genesis::Editor
