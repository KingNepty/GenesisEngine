#pragma once

/// @file AssetManager.h
/// @brief Runtime orchestrator for asset auto-import and hot-reload checks.
/// @details Composes AssetDatabase, AssetImporter, and FileWatcher from the
///          main thread. Detects changed/new source assets and queues reimport
///          requests. Also scans descriptors and runs NeedsReimport checks.

#include <Genesis/Asset/AssetDatabase.h>
#include <Genesis/Asset/AssetID.h>
#include <Genesis/Asset/AssetLoader.h>
#include <Genesis/Asset/AssetRegistry.h>
#include <Genesis/Core/Types.h>
#include <Genesis/Core/String/StringView.h>

#include <cstdio>
#include <cstring>

namespace Genesis::Core::Memory
{
class Allocator;
}

namespace Genesis::Asset
{
class AssetImporter;
}

namespace Genesis::Platform
{
class FileWatcher;
}

namespace Genesis::Runtime
{

class AssetManager
{
public:
    explicit AssetManager(Core::Memory::Allocator* allocator);
    ~AssetManager() = default;

    AssetManager(const AssetManager&)            = delete;
    AssetManager& operator=(const AssetManager&) = delete;
    AssetManager(AssetManager&&)                 = delete;
    AssetManager& operator=(AssetManager&&)      = delete;

    void Initialize(StringView projectRoot,
                    StringView projectAssetsRoot,
                    Asset::AssetDatabase* database,
                    Asset::AssetRegistry* registry,
                    Asset::AssetLoader* loader,
                    Asset::AssetImporter* importer,
                    Platform::FileWatcher* watcher);

    void Shutdown();

    /// @brief Updates auto-import state: watcher events + db scan + NeedsReimport.
    void Update();

    /// @brief Returns/queues loading for a runtime asset identified by stable AssetID.
    /// @details Resolves AssetID -> descriptor runtimePath in AssetDatabase,
    ///          registers/returns a typed runtime handle, and requests async load
    ///          when the current load state is Unloaded or Failed.
    template<typename T>
    [[nodiscard]] Asset::AssetHandle<T> GetAsset(Asset::AssetID assetId)
    {
        if (!m_initialized || !assetId.IsValid() ||
            m_database == nullptr || m_registry == nullptr)
        {
            return Asset::AssetHandle<T>::Invalid();
        }

        const Asset::AssetDescriptor* descriptor = m_database->FindByID(assetId);
        if (descriptor == nullptr || descriptor->runtimePath[0] == '\0')
        {
            return Asset::AssetHandle<T>::Invalid();
        }

        char resolvedRuntimePath[1024] = {};
        auto isAbsolutePath = [](const char* path) -> bool
        {
            if (path == nullptr || path[0] == '\0')
            {
                return false;
            }

            if ((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z'))
            {
                if (path[1] == ':')
                {
                    return true;
                }
            }

            return path[0] == '/' || path[0] == '\\';
        };

        if (isAbsolutePath(descriptor->runtimePath))
        {
            std::snprintf(resolvedRuntimePath,
                          sizeof(resolvedRuntimePath),
                          "%s",
                          descriptor->runtimePath);
        }
        else if (m_projectRoot[0] != '\0')
        {
            std::snprintf(resolvedRuntimePath,
                          sizeof(resolvedRuntimePath),
                          "%s/%s",
                          m_projectRoot,
                          descriptor->runtimePath);
        }
        else
        {
            std::snprintf(resolvedRuntimePath,
                          sizeof(resolvedRuntimePath),
                          "%s",
                          descriptor->runtimePath);
        }

        for (char* p = resolvedRuntimePath; *p != '\0'; ++p)
        {
            if (*p == '\\')
            {
                *p = '/';
            }
        }

        auto registerResult = m_registry->RegisterAsset<T>(StringView(resolvedRuntimePath));
        if (registerResult.IsError())
        {
            return Asset::AssetHandle<T>::Invalid();
        }

        const Asset::AssetHandle<T> handle = registerResult.Value();
        const auto stateResult = m_registry->GetState(handle.ToBase());
        if (stateResult.IsOk())
        {
            const Asset::AssetLoadState state = stateResult.Value();
            if ((state == Asset::AssetLoadState::Unloaded ||
                 state == Asset::AssetLoadState::Failed) && m_loader != nullptr)
            {
                static_cast<void>(m_loader->RequestLoad(
                    handle.ToBase(),
                    StringView(resolvedRuntimePath)));
            }
        }

        return handle;
    }

private:
    [[nodiscard]] bool IsSourceAssetPath(StringView relativePath) const;
    void NormalizeSlashes(char* path) const;
    void QueueReimportForRelativePath(StringView relativeAssetPath);
    void ScanAndQueueNeedsReimport();

    Core::Memory::Allocator* m_allocator = nullptr;
    Asset::AssetDatabase*    m_database = nullptr;
    Asset::AssetRegistry*    m_registry = nullptr;
    Asset::AssetLoader*      m_loader = nullptr;
    Asset::AssetImporter*    m_importer = nullptr;
    Platform::FileWatcher*   m_watcher = nullptr;

    char m_projectRoot[512]      = {};
    char m_projectAssetsRoot[512] = {};
    char m_assetsRootName[128]   = {};

    bool m_initialized = false;
    bool m_scanPending = true;
};

} // namespace Genesis::Runtime
