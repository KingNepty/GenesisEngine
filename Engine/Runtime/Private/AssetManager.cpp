/// @file AssetManager.cpp
/// @brief Runtime asset orchestration for auto-import and hot-reload.

#include <Genesis/Runtime/AssetManager.h>

#include <Genesis/Asset/AssetDatabase.h>
#include <Genesis/Asset/AssetDescriptor.h>
#include <Genesis/Asset/AssetImporter.h>
#include <Genesis/Runtime/Profiling/CPUTimer.h>
#include <Genesis/Core/Log/Log.h>
#include <Genesis/Platform/FileWatcher.h>

#include <cstdio>
#include <cstring>

namespace Genesis::Runtime
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Asset;

enum class AssetPathClass : u8
{
    Unsupported = 0,
    Source,
    InternalArtifact,
};

[[nodiscard]] bool EndsWithIgnoreCase(const char* text, const char* suffix)
{
    const usize textLen = std::strlen(text);
    const usize sufLen  = std::strlen(suffix);
    if (sufLen > textLen)
    {
        return false;
    }

    const char* tail = text + (textLen - sufLen);
    for (usize i = 0; i < sufLen; ++i)
    {
        char a = tail[i];
        char b = suffix[i];
        if (a >= 'A' && a <= 'Z') { a = static_cast<char>(a + 32); }
        if (b >= 'A' && b <= 'Z') { b = static_cast<char>(b + 32); }
        if (a != b)
        {
            return false;
        }
    }

    return true;
}

[[nodiscard]] bool ContainsIgnoreCase(const char* text, const char* token)
{
    if (text == nullptr || token == nullptr)
    {
        return false;
    }

    const usize textLen = std::strlen(text);
    const usize tokenLen = std::strlen(token);
    if (tokenLen == 0 || tokenLen > textLen)
    {
        return false;
    }

    for (usize i = 0; i <= textLen - tokenLen; ++i)
    {
        bool match = true;
        for (usize j = 0; j < tokenLen; ++j)
        {
            char a = text[i + j];
            char b = token[j];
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

[[nodiscard]] bool IsInternalArtifactPath(const char* path)
{
    if (path == nullptr || path[0] == '\0')
    {
        return false;
    }

    return EndsWithIgnoreCase(path, ".gena") ||
           EndsWithIgnoreCase(path, ".genasset") ||
           ContainsIgnoreCase(path, "/library/") ||
           ContainsIgnoreCase(path, "\\library\\") ||
           ContainsIgnoreCase(path, "/.genesiscache/") ||
           ContainsIgnoreCase(path, "\\.genesiscache\\");
}

[[nodiscard]] AssetPathClass ClassifyAssetPath(const char* path)
{
    if (path == nullptr || path[0] == '\0')
    {
        return AssetPathClass::Unsupported;
    }

    if (IsInternalArtifactPath(path))
    {
        return AssetPathClass::InternalArtifact;
    }

    if (EndsWithIgnoreCase(path, ".png")  ||
        EndsWithIgnoreCase(path, ".jpg")  ||
        EndsWithIgnoreCase(path, ".jpeg") ||
        EndsWithIgnoreCase(path, ".tga")  ||
        EndsWithIgnoreCase(path, ".bmp")  ||
        EndsWithIgnoreCase(path, ".gltf") ||
        EndsWithIgnoreCase(path, ".glb")  ||
        EndsWithIgnoreCase(path, ".fbx")  ||
        EndsWithIgnoreCase(path, ".obj")  ||
        EndsWithIgnoreCase(path, ".dae")  ||
        EndsWithIgnoreCase(path, ".3ds")  ||
        EndsWithIgnoreCase(path, ".ply")  ||
        EndsWithIgnoreCase(path, ".stl")  ||
        EndsWithIgnoreCase(path, ".x")    ||
        EndsWithIgnoreCase(path, ".blend"))
    {
        return AssetPathClass::Source;
    }

    return AssetPathClass::Unsupported;
}

} // anonymous namespace

AssetManager::AssetManager(Core::Memory::Allocator* allocator)
    : m_allocator(allocator)
{
}

void AssetManager::Initialize(StringView projectRoot,
                              StringView projectAssetsRoot,
                              Asset::AssetDatabase* database,
                              Asset::AssetRegistry* registry,
                              Asset::AssetLoader* loader,
                              Asset::AssetImporter* importer,
                              Platform::FileWatcher* watcher)
{
    m_database = database;
    m_registry = registry;
    m_loader   = loader;
    m_importer = importer;
    m_watcher  = watcher;

    const usize rootCopy = (projectRoot.Length() < sizeof(m_projectRoot) - 1)
                             ? projectRoot.Length()
                             : sizeof(m_projectRoot) - 1;
    std::memcpy(m_projectRoot, projectRoot.Data(), rootCopy);
    m_projectRoot[rootCopy] = '\0';

    const usize assetsCopy = (projectAssetsRoot.Length() < sizeof(m_projectAssetsRoot) - 1)
                               ? projectAssetsRoot.Length()
                               : sizeof(m_projectAssetsRoot) - 1;
    std::memcpy(m_projectAssetsRoot, projectAssetsRoot.Data(), assetsCopy);
    m_projectAssetsRoot[assetsCopy] = '\0';
    NormalizeSlashes(m_projectAssetsRoot);

    const char* rootName = m_projectAssetsRoot;
    for (const char* p = m_projectAssetsRoot; *p != '\0'; ++p)
    {
        if (*p == '/')
        {
            rootName = p + 1;
        }
    }

    const usize nameLen = std::strlen(rootName);
    const usize nameCopy = (nameLen < sizeof(m_assetsRootName) - 1) ? nameLen : sizeof(m_assetsRootName) - 1;
    std::memcpy(m_assetsRootName, rootName, nameCopy);
    m_assetsRootName[nameCopy] = '\0';

    m_initialized = true;
    m_scanPending = true;
}

void AssetManager::Shutdown()
{
    m_database = nullptr;
    m_registry = nullptr;
    m_loader   = nullptr;
    m_importer = nullptr;
    m_watcher  = nullptr;
    m_initialized = false;
    m_scanPending = false;
}

void AssetManager::NormalizeSlashes(char* path) const
{
    for (char* p = path; *p != '\0'; ++p)
    {
        if (*p == '\\')
        {
            *p = '/';
        }
    }
}

bool AssetManager::IsSourceAssetPath(StringView relativePath) const
{
    if (relativePath.IsEmpty())
    {
        return false;
    }

    char buffer[512] = {};
    const usize copyLen = (relativePath.Length() < sizeof(buffer) - 1)
                            ? relativePath.Length()
                            : sizeof(buffer) - 1;
    std::memcpy(buffer, relativePath.Data(), copyLen);
    buffer[copyLen] = '\0';

    return ClassifyAssetPath(buffer) == AssetPathClass::Source;
}

void AssetManager::QueueReimportForRelativePath(StringView relativeAssetPath)
{
    if (m_importer == nullptr || relativeAssetPath.IsEmpty() || !IsSourceAssetPath(relativeAssetPath))
    {
        return;
    }

    char sourcePath[512] = {};
    if (m_assetsRootName[0] != '\0')
    {
        std::snprintf(sourcePath,
                      sizeof(sourcePath),
                      "%s/%.*s",
                      m_assetsRootName,
                      static_cast<int>(relativeAssetPath.Length()),
                      relativeAssetPath.Data());
    }
    else
    {
        std::snprintf(sourcePath,
                      sizeof(sourcePath),
                      "%.*s",
                      static_cast<int>(relativeAssetPath.Length()),
                      relativeAssetPath.Data());
    }

    NormalizeSlashes(sourcePath);
    static_cast<void>(m_importer->RequestReimport(StringView(sourcePath), StringView(), Asset::GenaAssetType::Unknown));
}

void AssetManager::ScanAndQueueNeedsReimport()
{
    if (m_database == nullptr || m_importer == nullptr || m_assetsRootName[0] == '\0')
    {
        return;
    }

    m_database->ScanDirectory(StringView(m_projectAssetsRoot));

    static constexpr u32 kMaxDescriptors = 2048;
    const Asset::AssetDescriptor* descriptors[kMaxDescriptors] = {};
    const u32 descriptorCount = m_database->GetDescriptorsInDirectory(
        StringView(m_assetsRootName),
        descriptors,
        kMaxDescriptors);

    for (u32 i = 0; i < descriptorCount; ++i)
    {
        const Asset::AssetDescriptor* descriptor = descriptors[i];
        if (descriptor == nullptr)
        {
            continue;
        }

        if (!IsSourceAssetPath(StringView(descriptor->sourcePath)))
        {
            continue;
        }

        if (descriptor->NeedsReimport(StringView(m_projectRoot)))
        {
            static_cast<void>(m_importer->RequestReimport(
                StringView(descriptor->sourcePath),
                StringView(),
                Asset::GenaAssetType::Unknown));
        }
    }
}

void AssetManager::Update()
{
    CPU_SCOPED_TIMER("Asset system");

    if (!m_initialized || m_database == nullptr || m_importer == nullptr)
    {
        return;
    }

    bool hasRelevantFsChanges = false;

    if (m_watcher != nullptr && m_watcher->IsWatching())
    {
        Platform::FileChangeEvent events[64] = {};
        const u32 eventCount = m_watcher->PollChanges(events, 64);
        for (u32 i = 0; i < eventCount; ++i)
        {
            Platform::FileChangeEvent& event = events[i];
            NormalizeSlashes(event.path);
            NormalizeSlashes(event.newPath);

            const AssetPathClass oldPathClass = ClassifyAssetPath(event.path);
            const AssetPathClass newPathClass = ClassifyAssetPath(event.newPath);

            if (oldPathClass == AssetPathClass::InternalArtifact ||
                newPathClass == AssetPathClass::InternalArtifact)
            {
                hasRelevantFsChanges = true;
                continue;
            }

            if ((event.type == Platform::FileChangeType::Created ||
                 event.type == Platform::FileChangeType::Modified) &&
                oldPathClass == AssetPathClass::Source)
            {
                hasRelevantFsChanges = true;

                if (m_assetsRootName[0] != '\0')
                {
                    char sourceRel[512] = {};
                    std::snprintf(sourceRel, sizeof(sourceRel), "%s/%s", m_assetsRootName, event.path);
                    NormalizeSlashes(sourceRel);
                    if (event.type == Platform::FileChangeType::Created &&
                        m_database->FindBySourcePath(StringView(sourceRel)) == nullptr)
                    {
                        QueueReimportForRelativePath(StringView(event.path));
                    }
                }
            }

            if (event.type == Platform::FileChangeType::Renamed &&
                newPathClass == AssetPathClass::Source)
            {
                hasRelevantFsChanges = true;

                if (m_assetsRootName[0] != '\0')
                {
                    char sourceRel[512] = {};
                    std::snprintf(sourceRel, sizeof(sourceRel), "%s/%s", m_assetsRootName, event.newPath);
                    NormalizeSlashes(sourceRel);
                    if (m_database->FindBySourcePath(StringView(sourceRel)) == nullptr)
                    {
                        QueueReimportForRelativePath(StringView(event.newPath));
                    }
                }
            }
        }
    }

    if (m_scanPending || hasRelevantFsChanges)
    {
        ScanAndQueueNeedsReimport();
        m_scanPending = false;
    }
}

} // namespace Genesis::Runtime
