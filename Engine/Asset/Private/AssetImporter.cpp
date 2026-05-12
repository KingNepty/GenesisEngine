/// @file AssetImporter.cpp
/// @brief Implementation of the source-to-gena import pipeline and hot-reload.
/// @details Invokes GenesisImporter.exe as a child process, monitors completion,
///          and coordinates asset reload through the AssetRegistry.

#include <Genesis/Asset/AssetImporter.h>

#include <Genesis/Asset/AssetDatabase.h>
#include <Genesis/Asset/AssetDescriptor.h>
#include <Genesis/Asset/AssetID.h>
#include <Genesis/Asset/AssetLoader.h>
#include <Genesis/Asset/AssetRegistry.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Log/Log.h>
#include <Genesis/Core/Memory/Allocator.h>
#include <Genesis/Platform/FileSystem.h>

#include <ctime>
#include <filesystem>
#include <fstream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#undef CreateDirectory  // Win32 macro collides with Platform::CreateDirectory
#endif

#include <cstdio>
#include <cctype>
#include <cstring>
#include <vector>

namespace Genesis::Asset
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Asset;

[[nodiscard]] bool HasExtension(StringView path, const char* ext)
{
    const usize extLen = std::strlen(ext);
    if (path.Length() < extLen + 1)
    {
        return false;
    }

    // Find last '.' in path.
    usize dotPos = StringView::kNpos;
    for (usize i = path.Length(); i > 0; --i)
    {
        if (path[i - 1] == '.')
        {
            dotPos = i - 1;
            break;
        }
        if (path[i - 1] == '/' || path[i - 1] == '\\')
        {
            break;
        }
    }

    if (dotPos == StringView::kNpos)
    {
        return false;
    }

    StringView fileExt = path.Substr(dotPos);
    if (fileExt.Length() != extLen)
    {
        return false;
    }

    // Case-insensitive compare.
    for (usize i = 0; i < extLen; ++i)
    {
        char a = fileExt[i];
        char b = ext[i];
        if (a >= 'A' && a <= 'Z') { a = static_cast<char>(a + 32); }
        if (b >= 'A' && b <= 'Z') { b = static_cast<char>(b + 32); }
        if (a != b)
        {
            return false;
        }
    }

    return true;
}

[[nodiscard]] bool IsMeshExtension(StringView path)
{
    return HasExtension(path, ".gltf") ||
           HasExtension(path, ".glb")  ||
           HasExtension(path, ".fbx")  ||
           HasExtension(path, ".obj")  ||
           HasExtension(path, ".dae")  ||
           HasExtension(path, ".3ds")  ||
           HasExtension(path, ".ply")  ||
           HasExtension(path, ".stl")  ||
           HasExtension(path, ".x")    ||
           HasExtension(path, ".blend");
}

[[nodiscard]] bool IsTextureExtension(StringView path)
{
    return HasExtension(path, ".png")  ||
           HasExtension(path, ".jpg")  ||
           HasExtension(path, ".jpeg") ||
           HasExtension(path, ".tga")  ||
           HasExtension(path, ".bmp");
}

[[nodiscard]] bool IsMaterialExtension(StringView path)
{
    return HasExtension(path, ".gmat");
}

[[nodiscard]] bool IsAnimatorExtension(StringView path)
{
    return HasExtension(path, ".ganimator");
}

[[nodiscard]] bool IsKnownGenaAssetType(GenaAssetType type)
{
    switch (type)
    {
        case GenaAssetType::Mesh:
        case GenaAssetType::Texture:
        case GenaAssetType::Shader:
        case GenaAssetType::Material:
        case GenaAssetType::Scene:
        case GenaAssetType::Animation:
        case GenaAssetType::Skeleton:
            return true;
        default:
            return false;
    }
}

[[nodiscard]] GenaAssetType DetectGenaTypeFromFile(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open())
    {
        return GenaAssetType::Unknown;
    }

    GenaHeader header{};
    file.read(reinterpret_cast<char*>(&header), static_cast<std::streamsize>(sizeof(header)));
    if (!file.good())
    {
        return GenaAssetType::Unknown;
    }

    if (std::memcmp(header.magic, kGenaMagic, sizeof(kGenaMagic)) != 0)
    {
        return GenaAssetType::Unknown;
    }

    if (header.version != kGenaVersion)
    {
        return GenaAssetType::Unknown;
    }

    const GenaAssetType type = static_cast<GenaAssetType>(header.type);
    return IsKnownGenaAssetType(type) ? type : GenaAssetType::Unknown;
}

[[nodiscard]] bool IsAbsolutePath(const char* path)
{
    if (path == nullptr || path[0] == '\0')
    {
        return false;
    }

    if (path[0] == '/' || path[0] == '\\')
    {
        return true;
    }

    const char first = path[0];
    const bool drive = ((first >= 'A' && first <= 'Z') || (first >= 'a' && first <= 'z')) && path[1] == ':';
    return drive;
}

[[nodiscard]] std::string SanitizeToken(const std::string& value)
{
    std::string sanitized;
    sanitized.reserve(value.size());
    for (char c : value)
    {
        const bool alphaNum = (c >= 'a' && c <= 'z')
                            || (c >= 'A' && c <= 'Z')
                            || (c >= '0' && c <= '9');
        if (alphaNum || c == '_' || c == '-')
        {
            sanitized.push_back(c);
        }
        else
        {
            sanitized.push_back('_');
        }
    }

    if (sanitized.empty())
    {
        return std::string("asset");
    }

    return sanitized;
}

void NormalizeSlashes(char* path)
{
    if (path == nullptr)
    {
        return;
    }

    for (char* p = path; *p != '\0'; ++p)
    {
        if (*p == '\\')
        {
            *p = '/';
        }
    }
}

[[nodiscard]] bool MakeRelativeToProjectRoot(const char* projectRoot,
                                             StringView sourcePath,
                                             char* outRel,
                                             usize outRelSize)
{
    if (outRel == nullptr || outRelSize == 0)
    {
        return false;
    }

    outRel[0] = '\0';

    char src[1024] = {};
    const usize srcLen = (sourcePath.Length() < sizeof(src) - 1u)
        ? sourcePath.Length()
        : sizeof(src) - 1u;
    std::memcpy(src, sourcePath.Data(), srcLen);
    src[srcLen] = '\0';
    NormalizeSlashes(src);

    char root[1024] = {};
    if (projectRoot != nullptr)
    {
        const usize rootLen = std::strlen(projectRoot);
        const usize copy = (rootLen < sizeof(root) - 1u) ? rootLen : sizeof(root) - 1u;
        std::memcpy(root, projectRoot, copy);
        root[copy] = '\0';
        NormalizeSlashes(root);
    }

    if (root[0] != '\0')
    {
        const usize rootLen = std::strlen(root);
        if (std::strncmp(src, root, rootLen) == 0)
        {
            const char* rel = src + rootLen;
            if (*rel == '/' || *rel == '\\') { ++rel; }
            const usize relLen = std::strlen(rel);
            if (relLen + 1u > outRelSize)
            {
                return false;
            }
            std::memcpy(outRel, rel, relLen + 1u);
            return true;
        }
    }

    const usize len = std::strlen(src);
    if (len + 1u > outRelSize)
    {
        return false;
    }
    std::memcpy(outRel, src, len + 1u);
    return true;
}
} // anonymous namespace

AssetImporter::AssetImporter(
    Core::Memory::Allocator* allocator,
    AssetDatabase*           database,
    AssetRegistry*           registry,
    AssetLoader*             loader)
    : m_allocator(allocator)
    , m_database(database)
    , m_registry(registry)
    , m_loader(loader)
{
    GEN_ASSERT(allocator != nullptr, "AssetImporter: allocator must not be null");
    // database may be null in headless/runtime-only contexts.
}

AssetImporter::~AssetImporter()
{
    // Nothing to clean up — no heap allocations beyond what the allocator tracks.
}

void AssetImporter::SetImporterPath(StringView path)
{
    const usize copyLen = (path.Length() < sizeof(m_importerPath) - 1)
                            ? path.Length()
                            : sizeof(m_importerPath) - 1;
    std::memcpy(m_importerPath, path.Data(), copyLen);
    m_importerPath[copyLen] = '\0';
}

void AssetImporter::SetProjectRoot(StringView path)
{
    const usize copyLen = (path.Length() < sizeof(m_projectRoot) - 1)
                            ? path.Length()
                            : sizeof(m_projectRoot) - 1;
    std::memcpy(m_projectRoot, path.Data(), copyLen);
    m_projectRoot[copyLen] = '\0';

    // Ensure the Library/ cache directory exists.
    if (m_projectRoot[0] != '\0')
    {
        char libraryPath[512];
        std::snprintf(libraryPath, sizeof(libraryPath), "%s/Library", m_projectRoot);
        auto result = Platform::CreateDirectory(
            StringView(libraryPath, std::strlen(libraryPath)));
        if (result.IsError())
        {
            // AlreadyExists is expected on subsequent runs — not a real error.
            GEN_LOG_INFO(kLogCategory,
                         "[AssetImporter] Library directory ready: %s", libraryPath);
        }
        else
        {
            GEN_LOG_INFO(kLogCategory,
                         "[AssetImporter] Created Library directory: %s", libraryPath);
        }
    }
}

u32 AssetImporter::RequestReimport(
    StringView sourcePath,
    StringView outputPath,
    GenaAssetType type,
    const ImportSettings* importSettings)
{
    if (sourcePath.IsEmpty())
    {
        GEN_LOG_WARN(kLogCategory, "[AssetImporter] Empty source path");
        return 0;
    }

    if (m_requestCount >= kMaxPendingRequests)
    {
        GEN_LOG_WARN(kLogCategory, "[AssetImporter] Too many pending reimport requests");
        return 0;
    }

    // Auto-detect type if not specified.
    if (type == GenaAssetType::Unknown)
    {
        type = DetectAssetType(sourcePath);
        if (type == GenaAssetType::Unknown)
        {
            GEN_LOG_WARN(kLogCategory, "[AssetImporter] Cannot detect asset type for: %.*s",
                         static_cast<int>(sourcePath.Length()), sourcePath.Data());
            return 0;
        }
    }

    // Derive output path if not specified.
    char derivedOutput[512] = {};
    if (outputPath.IsEmpty())
    {
        if (!DeriveOutputPath(sourcePath, derivedOutput, sizeof(derivedOutput)))
        {
            GEN_LOG_WARN(kLogCategory, "[AssetImporter] Cannot derive output path for: %.*s",
                         static_cast<int>(sourcePath.Length()), sourcePath.Data());
            return 0;
        }
        outputPath = StringView(derivedOutput);
    }

    ReimportRequest& req = m_requests[m_requestCount];
    std::memset(&req, 0, sizeof(ReimportRequest));

    const usize srcCopy = (sourcePath.Length() < sizeof(req.sourcePath) - 1)
                            ? sourcePath.Length()
                            : sizeof(req.sourcePath) - 1;
    std::memcpy(req.sourcePath, sourcePath.Data(), srcCopy);
    req.sourcePath[srcCopy] = '\0';

    const usize outCopy = (outputPath.Length() < sizeof(req.outputPath) - 1)
                            ? outputPath.Length()
                            : sizeof(req.outputPath) - 1;
    std::memcpy(req.outputPath, outputPath.Data(), outCopy);
    req.outputPath[outCopy] = '\0';

    req.assetType = type;
    req.hasImportSettings = false;
    if (importSettings != nullptr)
    {
        req.importSettings = *importSettings;
        req.hasImportSettings = true;
    }
    req.completed = false;
    req.success   = false;
    req.requestId = m_nextRequestId++;

    ++m_requestCount;

    GEN_LOG_INFO(kLogCategory, "[AssetImporter] Queued reimport: %s -> %s",
                 req.sourcePath, req.outputPath);

    return req.requestId;
}

bool AssetImporter::ApplyImportSettings(const ImportSettings& settings)
{
    if (m_database == nullptr || m_projectRoot[0] == '\0' || settings.sourcePath[0] == '\0')
    {
        return false;
    }

    char absOutput[1024] = {};
    if (!DeriveOutputPath(StringView(settings.sourcePath), absOutput, sizeof(absOutput)))
    {
        return false;
    }

    char relSrc[512] = {};
    if (!MakeRelativeToProjectRoot(m_projectRoot,
                                   StringView(settings.sourcePath, std::strlen(settings.sourcePath)),
                                   relSrc,
                                   sizeof(relSrc)))
    {
        return false;
    }

    const AssetDescriptor* existing = m_database->FindBySourcePath(StringView(relSrc, std::strlen(relSrc)));
    if (existing == nullptr)
    {
        return false;
    }

    AssetDescriptor updated = *existing;
    updated.textureSettings = settings.texture;
    updated.meshSettings = settings.mesh;

    char sidecarPath[1024] = {};
    std::snprintf(sidecarPath, sizeof(sidecarPath), "%s/%s.genasset", m_projectRoot, relSrc);
    auto saveRes = SaveDescriptor(updated, StringView(sidecarPath, std::strlen(sidecarPath)));
    if (saveRes.IsError())
    {
        return false;
    }

    m_database->RegisterDescriptor(updated);
    return true;
}

u32 AssetImporter::PumpCompleted()
{
    u32 completedCount = 0;

    for (u32 i = 0; i < m_requestCount; )
    {
        ReimportRequest& req = m_requests[i];

        if (!req.completed)
        {
            // Execute the import synchronously (blocking).
            req.success   = RunImporter(
                StringView(req.sourcePath),
                StringView(req.outputPath),
                req.assetType,
                req.hasImportSettings ? &req.importSettings : nullptr);
            req.completed = true;
        }

        if (req.completed)
        {
            if (req.success)
            {
                GEN_LOG_INFO(kLogCategory, "[AssetImporter] Reimport succeeded: %s",
                             req.outputPath);

                char runtimePathForReload[512] = {};

                // Update the descriptor: refresh source hash and import timestamp.
                if (m_database != nullptr && m_projectRoot[0] != '\0')
                {
                    // Derive relative source path.
                    char relSrc[512] = {};
                    const usize rootLen = std::strlen(m_projectRoot);
                    const char* src = req.sourcePath;

                    if (std::strncmp(src, m_projectRoot, rootLen) == 0)
                    {
                        const char* rel = src + rootLen;
                        if (*rel == '/' || *rel == '\\') { ++rel; }
                        std::snprintf(relSrc, sizeof(relSrc), "%s", rel);
                        for (char* p = relSrc; *p != '\0'; ++p)
                        {
                            if (*p == '\\') { *p = '/'; }
                        }
                    }
                    else
                    {
                        std::snprintf(relSrc, sizeof(relSrc), "%s", src);
                    }

                    if (relSrc[0] != '\0')
                    {
                        const AssetDescriptor* existing =
                            m_database->FindBySourcePath(
                                StringView(relSrc, std::strlen(relSrc)));

                        if (existing != nullptr)
                        {
                            AssetDescriptor updated = *existing;
                            GenaAssetType importedOutputType = GenaAssetType::Unknown;
                            if (updated.runtimePath[0] != '\0')
                            {
                                const std::filesystem::path runtimeAbs =
                                    std::filesystem::path(m_projectRoot) / updated.runtimePath;
                                importedOutputType = DetectGenaTypeFromFile(runtimeAbs);
                                if (importedOutputType != GenaAssetType::Unknown)
                                {
                                    updated.assetType = importedOutputType;
                                }
                            }

                            // Recompute source hash against the (now up-to-date) file.
                            char absSource[1024];
                            std::snprintf(absSource, sizeof(absSource),
                                          "%s/%s", m_projectRoot, relSrc);
                            updated.sourceHash =
                                HashSourceFile(StringView(absSource, std::strlen(absSource)));
                            updated.lastImportTime = static_cast<i64>(std::time(nullptr));

                            // Persist updated sidecar.
                            char sidecarPath[1024];
                            std::snprintf(sidecarPath, sizeof(sidecarPath),
                                          "%s/%s.genasset", m_projectRoot, relSrc);
                            auto saveRes = SaveDescriptor(
                                updated,
                                StringView(sidecarPath, std::strlen(sidecarPath)));
                            if (saveRes.IsError())
                            {
                                GEN_LOG_WARN(kLogCategory,
                                    "[AssetImporter] Failed to update sidecar for '%s'",
                                    relSrc);
                            }

                            m_database->RegisterDescriptor(updated);

                            if (updated.runtimePath[0] != '\0')
                            {
                                std::snprintf(runtimePathForReload,
                                              sizeof(runtimePathForReload),
                                              "%s",
                                              updated.runtimePath);
                            }
                        }
                    }
                }

                // Register extracted generated assets for mesh/animation imports so they are selectable
                // by AssetID in inspector/material editors.
                if ((req.assetType == GenaAssetType::Mesh || req.assetType == GenaAssetType::Animation)
                    && m_database != nullptr && m_projectRoot[0] != '\0')
                {
                    char relSrc[512] = {};
                    if (MakeRelativeToProjectRoot(
                            m_projectRoot,
                            StringView(req.sourcePath, std::strlen(req.sourcePath)),
                            relSrc,
                            sizeof(relSrc)))
                    {
                        const AssetDescriptor* meshDesc =
                            m_database->FindBySourcePath(StringView(relSrc, std::strlen(relSrc)));
                        if (meshDesc != nullptr &&
                            (meshDesc->meshSettings.extractMaterials
                             || meshDesc->meshSettings.extractTextures
                             || meshDesc->meshSettings.importAnimations))
                        {
                            std::filesystem::path sourceAbs;
                            if (IsAbsolutePath(req.sourcePath))
                            {
                                sourceAbs = std::filesystem::path(req.sourcePath);
                            }
                            else
                            {
                                sourceAbs = std::filesystem::path(m_projectRoot) / req.sourcePath;
                            }

                            std::error_code ec;
                            const std::filesystem::path extractedDir =
                                sourceAbs.parent_path() /
                                (SanitizeToken(sourceAbs.stem().string()) + "_extracted");
                            if (std::filesystem::exists(extractedDir, ec) && !ec)
                            {
                                AssetID extractedSkeletonAssetId = AssetID::Invalid();
                                std::vector<AssetDescriptor> generatedDescriptors{};
                                std::vector<std::string> generatedSidecars{};

                                for (const std::filesystem::directory_entry& entry :
                                     std::filesystem::directory_iterator(extractedDir, ec))
                                {
                                    if (ec || !entry.is_regular_file())
                                    {
                                        continue;
                                    }

                                    const std::filesystem::path absPath = entry.path();
                                    std::string ext = absPath.extension().string();
                                    for (char& c : ext)
                                    {
                                        if (c >= 'A' && c <= 'Z')
                                        {
                                            c = static_cast<char>(c + 32);
                                        }
                                    }
                                    GenaAssetType generatedType = GenaAssetType::Unknown;
                                    if (ext == ".gmat")
                                    {
                                        generatedType = GenaAssetType::Material;
                                    }
                                    else if (ext == ".gena")
                                    {
                                        generatedType = DetectGenaTypeFromFile(absPath);
                                    }
                                    else if (ext == ".png" || ext == ".jpg" || ext == ".jpeg"
                                          || ext == ".tga" || ext == ".bmp")
                                    {
                                        generatedType = GenaAssetType::Texture;
                                    }

                                    if (generatedType == GenaAssetType::Unknown)
                                    {
                                        continue;
                                    }

                                    const std::string absString = absPath.generic_string();
                                    char relGenerated[1024] = {};
                                    if (!MakeRelativeToProjectRoot(
                                            m_projectRoot,
                                            StringView(absString.c_str(), absString.size()),
                                            relGenerated,
                                            sizeof(relGenerated)))
                                    {
                                        continue;
                                    }

                                    const AssetDescriptor* existingGenerated =
                                        m_database->FindBySourcePath(
                                            StringView(relGenerated, std::strlen(relGenerated)));

                                    AssetDescriptor genDesc{};
                                    if (existingGenerated != nullptr)
                                    {
                                        genDesc = *existingGenerated;
                                    }
                                    else
                                    {
                                        genDesc.assetId = AssetID::Generate();
                                    }

                                    genDesc.assetType = generatedType;
                                    std::snprintf(genDesc.sourcePath,
                                                  sizeof(genDesc.sourcePath),
                                                  "%s",
                                                  relGenerated);
                                    std::snprintf(genDesc.runtimePath,
                                                  sizeof(genDesc.runtimePath),
                                                  "%s",
                                                  relGenerated);

                                    genDesc.sourceHash = HashSourceFile(
                                        StringView(absString.c_str(), absString.size()));
                                    genDesc.lastImportTime = static_cast<i64>(std::time(nullptr));

                                    if (generatedType == GenaAssetType::Skeleton)
                                    {
                                        extractedSkeletonAssetId = genDesc.assetId;
                                    }

                                    char sidecarPath[1200] = {};
                                    std::snprintf(sidecarPath,
                                                  sizeof(sidecarPath),
                                                  "%s/%s.genasset",
                                                  m_projectRoot,
                                                  relGenerated);

                                    generatedDescriptors.push_back(genDesc);
                                    generatedSidecars.emplace_back(sidecarPath);
                                }

                                if (extractedSkeletonAssetId.IsValid())
                                {
                                    for (AssetDescriptor& genDesc : generatedDescriptors)
                                    {
                                        if (genDesc.assetType == GenaAssetType::Animation)
                                        {
                                            genDesc.dependencyCount = 1u;
                                            genDesc.dependencies[0] = extractedSkeletonAssetId;
                                        }
                                    }
                                }

                                for (usize generatedIndex = 0; generatedIndex < generatedDescriptors.size(); ++generatedIndex)
                                {
                                    AssetDescriptor& genDesc = generatedDescriptors[generatedIndex];
                                    const std::string& sidecarPath = generatedSidecars[generatedIndex];
                                    (void)SaveDescriptor(genDesc,
                                        StringView(sidecarPath.c_str(), sidecarPath.size()));
                                    m_database->RegisterDescriptor(genDesc);
                                }

                                if (meshDesc != nullptr && extractedSkeletonAssetId.IsValid())
                                {
                                    AssetDescriptor updatedMeshDesc = *meshDesc;
                                    updatedMeshDesc.dependencyCount = 1u;
                                    updatedMeshDesc.dependencies[0] = extractedSkeletonAssetId;

                                    char sidecarPath[1200] = {};
                                    std::snprintf(sidecarPath,
                                                  sizeof(sidecarPath),
                                                  "%s/%s.genasset",
                                                  m_projectRoot,
                                                  relSrc);
                                    (void)SaveDescriptor(
                                        updatedMeshDesc,
                                        StringView(sidecarPath, std::strlen(sidecarPath)));
                                    m_database->RegisterDescriptor(updatedMeshDesc);
                                }
                            }
                        }
                    }
                }

                if (runtimePathForReload[0] != '\0' && m_registry != nullptr && m_loader != nullptr)
                {
                    const StringView runtimePathView(runtimePathForReload, std::strlen(runtimePathForReload));
                    const AssetHandleBase handle = m_registry->FindHandleByPath(runtimePathView);
                    if (handle.IsValid())
                    {
                        static_cast<void>(ReloadAsset(handle, runtimePathView));
                    }
                }
            }
            else
            {
                GEN_LOG_ERROR(kLogCategory, "[AssetImporter] Reimport failed: %s",
                              req.sourcePath);
            }

            // Remove from array by swapping with last.
            m_requests[i] = m_requests[m_requestCount - 1];
            --m_requestCount;
            ++completedCount;
            // Don't increment i — check the swapped element.
        }
        else
        {
            ++i;
        }
    }

    return completedCount;
}

bool AssetImporter::HasPendingRequests() const
{
    return m_requestCount > 0;
}

u32 AssetImporter::GetPendingCount() const
{
    return m_requestCount;
}

GenaAssetType AssetImporter::DetectAssetType(StringView path)
{
    if (IsMeshExtension(path))
    {
        return GenaAssetType::Mesh;
    }
    if (IsTextureExtension(path))
    {
        return GenaAssetType::Texture;
    }
    if (IsMaterialExtension(path))
    {
        return GenaAssetType::Material;
    }
    if (IsAnimatorExtension(path))
    {
        return GenaAssetType::Animator;
    }
    return GenaAssetType::Unknown;
}

bool AssetImporter::DeriveOutputPath(
    StringView sourcePath,
    char* outBuffer,
    usize bufferSize)
{
    if (sourcePath.IsEmpty() || outBuffer == nullptr || bufferSize < 32u)
    {
        return false;
    }

    // ── Step 1: compute project-relative source path ──────────────────────
    // sourcePath may be absolute (e.g. W:/Project/Assets/Plant01.fbx) or
    // already relative (e.g. Assets/Plant01.fbx). Strip the project root
    // prefix to get the canonical relative form for DB lookups.
    char relSrc[512] = {};
    const usize rootLen = std::strlen(m_projectRoot);

    if (rootLen > 0u && sourcePath.Length() > rootLen
        && std::strncmp(sourcePath.Data(), m_projectRoot, rootLen) == 0)
    {
        // Absolute path — strip the prefix.
        const char* rel = sourcePath.Data() + rootLen;
        if (*rel == '/' || *rel == '\\') { ++rel; }
        const usize relLen = std::strlen(rel);
        if (relLen < sizeof(relSrc))
        {
            std::memcpy(relSrc, rel, relLen + 1u);
        }
    }
    else
    {
        // Assume already relative or no project root set.
        const usize srcLen = (sourcePath.Length() < sizeof(relSrc) - 1u)
                               ? sourcePath.Length()
                               : sizeof(relSrc) - 1u;
        std::memcpy(relSrc, sourcePath.Data(), srcLen);
        relSrc[srcLen] = '\0';
    }

    // Normalise path separators to forward slashes.
    for (char* p = relSrc; *p != '\0'; ++p)
    {
        if (*p == '\\') { *p = '/'; }
    }

    // ── Step 2: look up existing descriptor in the database ───────────────
    if (m_database != nullptr && relSrc[0] != '\0')
    {
        const AssetDescriptor* existing =
            m_database->FindBySourcePath(StringView(relSrc, std::strlen(relSrc)));

        if (existing != nullptr && existing->runtimePath[0] != '\0')
        {
            // Build absolute output path from the stored relative runtime path.
            if (rootLen > 0u)
            {
                const usize rtLen = std::strlen(existing->runtimePath);
                if (rootLen + 1u + rtLen + 1u > bufferSize) { return false; }

                std::memcpy(outBuffer, m_projectRoot, rootLen);
                outBuffer[rootLen] = '/';
                std::memcpy(outBuffer + rootLen + 1u, existing->runtimePath, rtLen + 1u);
            }
            else
            {
                const usize rtLen = std::strlen(existing->runtimePath);
                if (rtLen + 1u > bufferSize) { return false; }
                std::memcpy(outBuffer, existing->runtimePath, rtLen + 1u);
            }

           // GEN_LOG_INFO(kLogCategory,
            //             "[AssetImporter] Using existing cache path for '%s': %s",
             //            relSrc, outBuffer);
            return true;
        }
    }

    // ── Step 3: generate a new GUID and Library/ path ─────────────────────
    const AssetID newId = AssetID::Generate();
    char idStr[34] = {};
    newId.ToString(idStr, sizeof(idStr));

    // Relative runtime path: "Library/<guid>.gena"
    char relRuntime[512];
    std::snprintf(relRuntime, sizeof(relRuntime), "Library/%s.gena", idStr);

    // Absolute output path returned to the caller.
    if (rootLen > 0u)
    {
        const usize rtLen = std::strlen(relRuntime);
        if (rootLen + 1u + rtLen + 1u > bufferSize) { return false; }

        std::memcpy(outBuffer, m_projectRoot, rootLen);
        outBuffer[rootLen] = '/';
        std::memcpy(outBuffer + rootLen + 1u, relRuntime, rtLen + 1u);
    }
    else
    {
        const usize rtLen = std::strlen(relRuntime);
        if (rtLen + 1u > bufferSize) { return false; }
        std::memcpy(outBuffer, relRuntime, rtLen + 1u);
    }

    GEN_LOG_INFO(kLogCategory,
                 "[AssetImporter] Generated new cache path for '%s': %s",
                 relSrc[0] != '\0' ? relSrc : "(unknown)", outBuffer);

    // ── Step 4: create an AssetDescriptor and persist the sidecar ─────────
    if (m_database != nullptr && relSrc[0] != '\0')
    {
        AssetDescriptor desc{};
        desc.assetId   = newId;
        desc.assetType = DetectAssetType(sourcePath);

        const usize srcLen = std::strlen(relSrc);
        std::memcpy(desc.sourcePath, relSrc, srcLen + 1u);

        const usize rtLen = std::strlen(relRuntime);
        std::memcpy(desc.runtimePath, relRuntime, rtLen + 1u);

        // Compute initial source hash so the first import baseline is recorded.
        char absSource[1024];
        if (rootLen > 0u)
        {
            std::snprintf(absSource, sizeof(absSource), "%s/%s", m_projectRoot, relSrc);
        }
        else
        {
            std::snprintf(absSource, sizeof(absSource), "%s", relSrc);
        }
        desc.sourceHash = HashSourceFile(StringView(absSource, std::strlen(absSource)));

        // Save the .genasset sidecar alongside the source file.
        if (rootLen > 0u)
        {
            char sidecarPath[1024];
            std::snprintf(sidecarPath, sizeof(sidecarPath),
                          "%s/%s.genasset", m_projectRoot, relSrc);
            auto saveResult = SaveDescriptor(
                desc, StringView(sidecarPath, std::strlen(sidecarPath)));
            if (saveResult.IsError())
            {
                GEN_LOG_WARN(kLogCategory,
                             "[AssetImporter] Failed to save sidecar for '%s'", relSrc);
            }
        }

        m_database->RegisterDescriptor(desc);
    }

    return true;
}

bool AssetImporter::ReloadAsset(AssetHandleBase handle, StringView genaPath)
{
    if (!handle.IsValid() || genaPath.IsEmpty())
    {
        return false;
    }

    if (m_registry == nullptr || m_loader == nullptr)
    {
        return false;
    }

    // Force the asset back to Unloaded state so the loader can re-load it.
    auto stateResult = m_registry->GetState(handle);
    if (stateResult.IsOk())
    {
        AssetLoadState currentState = stateResult.Value();
        if (currentState == AssetLoadState::Loaded)
        {
            // Transition: Loaded -> Unloaded (force reset for reload).
            // We need to clear the binary data and reset state.
            auto clearResult = m_registry->SetState(handle, AssetLoadState::Unloaded);
            if (clearResult.IsError())
            {
                GEN_LOG_WARN(kLogCategory,
                    "[AssetImporter] Failed to reset asset state for reload");
            }
        }
    }

    // Request re-load through the standard async loader.
    auto loadResult = m_loader->RequestLoad(handle, genaPath);
    if (loadResult.IsError())
    {
        GEN_LOG_ERROR(kLogCategory, "[AssetImporter] Failed to request reload for: %.*s",
                      static_cast<int>(genaPath.Length()), genaPath.Data());
        return false;
    }

    GEN_LOG_INFO(kLogCategory, "[AssetImporter] Reload requested for: %.*s",
                 static_cast<int>(genaPath.Length()), genaPath.Data());
    return true;
}

bool AssetImporter::RunImporter(
    StringView sourcePath,
    StringView outputPath,
    GenaAssetType type,
    const ImportSettings* importSettings)
{
    if (type == GenaAssetType::Material || type == GenaAssetType::Animator)
    {
        // Source-authored logical assets do not require GenesisImporter conversion.
        return true;
    }

    if (m_importerPath[0] == '\0')
    {
        GEN_LOG_ERROR(kLogCategory, "[AssetImporter] Importer path not set");
        return false;
    }

#ifdef _WIN32
    // Build command line.
    char cmdLine[4096] = {};
    const char* typeStr = "mesh";
    if (type == GenaAssetType::Texture)
    {
        typeStr = "texture";
    }

    const bool usesMeshImportPipeline =
        (type == GenaAssetType::Mesh || type == GenaAssetType::Animation);

    bool generateNormals = true;
    bool generateTangents = true;
    bool joinIdenticalVerts = true;
    bool optimizeMeshes = true;
    bool importAnimations = true;
    bool combineMeshes = true;
    bool preserveNodeInstancing = false;
    bool extractTextures = true;
    bool extractMaterials = true;
    float scaleFactor = 1.0f;
    if (usesMeshImportPipeline)
    {
        if (importSettings != nullptr)
        {
            generateNormals = importSettings->mesh.generateNormals;
            generateTangents = importSettings->mesh.generateTangents;
            joinIdenticalVerts = importSettings->mesh.joinIdenticalVerts;
            optimizeMeshes = importSettings->mesh.optimizeMeshes;
            importAnimations = importSettings->mesh.importAnimations;
            combineMeshes = importSettings->mesh.combineMeshes;
            preserveNodeInstancing = importSettings->mesh.preserveNodeInstancing;
            extractTextures = importSettings->mesh.extractTextures;
            extractMaterials = importSettings->mesh.extractMaterials;
            scaleFactor = importSettings->mesh.scaleFactor;
        }
        else if (m_database != nullptr)
        {
            char relSrc[512] = {};
            if (MakeRelativeToProjectRoot(m_projectRoot, sourcePath, relSrc, sizeof(relSrc)))
            {
                if (const AssetDescriptor* desc =
                        m_database->FindBySourcePath(StringView(relSrc, std::strlen(relSrc))))
                {
                    generateNormals = desc->meshSettings.generateNormals;
                    generateTangents = desc->meshSettings.generateTangents;
                    joinIdenticalVerts = desc->meshSettings.joinIdenticalVerts;
                    optimizeMeshes = desc->meshSettings.optimizeMeshes;
                    importAnimations = desc->meshSettings.importAnimations;
                    combineMeshes = desc->meshSettings.combineMeshes;
                    preserveNodeInstancing = desc->meshSettings.preserveNodeInstancing;
                    extractTextures = desc->meshSettings.extractTextures;
                    extractMaterials = desc->meshSettings.extractMaterials;
                    scaleFactor = desc->meshSettings.scaleFactor;
                }
            }
        }
    }

    if (extractMaterials)
    {
        extractTextures = true;
    }

    char extraArgs[1024] = {};
    auto appendFlag = [&extraArgs](const char* flag)
    {
        if (flag == nullptr || flag[0] == '\0')
        {
            return;
        }

        const usize current = std::strlen(extraArgs);
        const usize incoming = std::strlen(flag);
        if (current + incoming + 1u >= sizeof(extraArgs))
        {
            return;
        }

        std::memcpy(extraArgs + current, flag, incoming + 1u);
    };

    if (usesMeshImportPipeline)
    {
        appendFlag(generateNormals ? " --generate-normals" : " --no-generate-normals");
        appendFlag(generateTangents ? " --generate-tangents" : " --no-generate-tangents");
        appendFlag(joinIdenticalVerts ? " --join-identical-verts" : " --no-join-identical-verts");
        appendFlag(optimizeMeshes ? " --optimize-meshes" : " --no-optimize-meshes");
        appendFlag(importAnimations ? " --import-animations" : " --no-import-animations");
        appendFlag(combineMeshes ? " --combine-meshes" : " --no-combine-meshes");
        appendFlag(extractTextures ? " --extract-textures" : " --no-extract-textures");
        appendFlag(extractMaterials ? " --extract-materials" : " --no-extract-materials");
        if (preserveNodeInstancing)
        {
            appendFlag(" --preserve-node-instancing");
        }

        char scaleArg[64] = {};
        std::snprintf(scaleArg, sizeof(scaleArg), " --scale %.6f", scaleFactor);
        appendFlag(scaleArg);
    }

    std::snprintf(cmdLine, sizeof(cmdLine),
        "\"%s\" --input \"%.*s\" --output \"%.*s\" --type %s%s",
        m_importerPath,
        static_cast<int>(sourcePath.Length()), sourcePath.Data(),
        static_cast<int>(outputPath.Length()), outputPath.Data(),
        typeStr,
        extraArgs);

    GEN_LOG_INFO(kLogCategory, "[AssetImporter] Running: %s", cmdLine);

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;

    PROCESS_INFORMATION pi{};

    BOOL created = ::CreateProcessA(
        nullptr,
        cmdLine,
        nullptr,
        nullptr,
        FALSE,
        CREATE_NO_WINDOW,
        nullptr,
        (m_projectRoot[0] != '\0') ? m_projectRoot : nullptr,
        &si,
        &pi);

    if (!created)
    {
        GEN_LOG_ERROR(kLogCategory, "[AssetImporter] CreateProcess failed: %u",
                      ::GetLastError());
        return false;
    }

    // Wait for completion with a timeout (30 seconds).
    DWORD waitResult = ::WaitForSingleObject(pi.hProcess, 30000);
    if (waitResult != WAIT_OBJECT_0)
    {
        GEN_LOG_ERROR(kLogCategory, "[AssetImporter] Import process timed out or failed");
        ::TerminateProcess(pi.hProcess, 1);
        ::CloseHandle(pi.hProcess);
        ::CloseHandle(pi.hThread);
        return false;
    }

    DWORD exitCode = 1;
    ::GetExitCodeProcess(pi.hProcess, &exitCode);
    ::CloseHandle(pi.hProcess);
    ::CloseHandle(pi.hThread);

    if (exitCode != 0)
    {
        GEN_LOG_ERROR(kLogCategory, "[AssetImporter] Importer exited with code %u", exitCode);
        return false;
    }

    return true;
#else
    GEN_LOG_ERROR(kLogCategory, "[AssetImporter] Not implemented on this platform");
    return false;
#endif
}

} // namespace Genesis::Asset
