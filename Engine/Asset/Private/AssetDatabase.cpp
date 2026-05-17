/// @file AssetDatabase.cpp
/// @brief Implementation of the project-wide asset catalog.

#include <Genesis/Asset/AssetDatabase.h>

#include <Genesis/Asset/AssetDescriptor.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Containers/Hash.h>
#include <Genesis/Core/Log/Log.h>
#include <Genesis/Core/Memory/Allocator.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#endif

#include <cstring>
#include <cstdio>
#include <vector>

namespace Genesis::Asset
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Asset;

/// @brief Magic bytes for the binary database file format ("GNDB").
static constexpr char kGndbMagic[4] = {'G', 'N', 'D', 'B'};

/// @brief Current binary database format version.
static constexpr u32 kGndbVersion = 3u;
static constexpr u32 kMaxSerializedMeshLods = 16u;

// ── Shared I/O Helpers ────────────────────────────────────────────────────────

[[nodiscard]] bool WriteBytes(FILE* f, const void* data, usize size)
{
    return std::fwrite(data, 1u, size, f) == size;
}

[[nodiscard]] bool ReadBytes(FILE* f, void* data, usize size)
{
    return std::fread(data, 1u, size, f) == size;
}

[[nodiscard]] static std::vector<MeshLOD> BuildEffectiveMeshLodsForWrite(const AssetDescriptor& desc)
{
    if (desc.assetType != GenaAssetType::Mesh)
    {
        return {};
    }

    std::vector<MeshLOD> lods = desc.lods;
    if (lods.empty())
    {
        MeshLOD lod0{};
        lod0.mesh = desc.assetId;
        lods.push_back(lod0);
    }

    if (!lods.empty() && !lods[0].mesh.IsValid())
    {
        lods[0].mesh = desc.assetId;
    }

    if (lods.size() > kMaxSerializedMeshLods)
    {
        lods.resize(kMaxSerializedMeshLods);
    }

    return lods;
}

static void EnsureLoadedMeshLods(AssetDescriptor& desc)
{
    if (desc.assetType != GenaAssetType::Mesh)
    {
        desc.lods.clear();
        return;
    }

    if (desc.lods.empty())
    {
        MeshLOD lod0{};
        lod0.mesh = desc.assetId;
        desc.lods.push_back(lod0);
        return;
    }

    if (!desc.lods[0].mesh.IsValid())
    {
        desc.lods[0].mesh = desc.assetId;
    }
}

// ── Descriptor Body Serialization ────────────────────────────────────────────

/// @brief Writes all descriptor fields (excluding any file header) to `f`.
[[nodiscard]] bool WriteDescriptorBody(FILE* f, const AssetDescriptor& desc)
{
    bool ok = true;

    ok = ok && WriteBytes(f, &desc.assetId.high, sizeof(desc.assetId.high));
    ok = ok && WriteBytes(f, &desc.assetId.low,  sizeof(desc.assetId.low));

    const u32 assetTypeRaw = static_cast<u32>(desc.assetType);
    ok = ok && WriteBytes(f, &assetTypeRaw,        sizeof(assetTypeRaw));
    ok = ok && WriteBytes(f, &desc.sourceHash,      sizeof(desc.sourceHash));
    ok = ok && WriteBytes(f, &desc.lastImportTime,  sizeof(desc.lastImportTime));

    const u32 depCount = (desc.dependencyCount <= kMaxAssetDependencies)
                           ? desc.dependencyCount
                           : kMaxAssetDependencies;
    ok = ok && WriteBytes(f, &depCount, sizeof(depCount));

    const u32 srcLen = static_cast<u32>(std::strlen(desc.sourcePath));
    const u32 rtLen  = static_cast<u32>(std::strlen(desc.runtimePath));
    ok = ok && WriteBytes(f, &srcLen, sizeof(srcLen));
    ok = ok && WriteBytes(f, &rtLen,  sizeof(rtLen));

    const u8 texGenMips  = desc.textureSettings.generateMips   ? 1u : 0u;
    const u8 texSrgb     = desc.textureSettings.srgb           ? 1u : 0u;
    const u8 texFlipV    = desc.textureSettings.flipVertically  ? 1u : 0u;
    const u8 texPad      = 0u;
    ok = ok && WriteBytes(f, &texGenMips,  sizeof(texGenMips));
    ok = ok && WriteBytes(f, &texSrgb,     sizeof(texSrgb));
    ok = ok && WriteBytes(f, &texFlipV,    sizeof(texFlipV));
    ok = ok && WriteBytes(f, &texPad,      sizeof(texPad));
    ok = ok && WriteBytes(f, &desc.textureSettings.maxWidth,  sizeof(desc.textureSettings.maxWidth));
    ok = ok && WriteBytes(f, &desc.textureSettings.maxHeight, sizeof(desc.textureSettings.maxHeight));

    const u8 mGenNormals  = desc.meshSettings.generateNormals    ? 1u : 0u;
    const u8 mGenTangents = desc.meshSettings.generateTangents   ? 1u : 0u;
    const u8 mJoinVerts   = desc.meshSettings.joinIdenticalVerts  ? 1u : 0u;
    const u8 mOptimize    = desc.meshSettings.optimizeMeshes     ? 1u : 0u;
    const u8 mExtractTextures = desc.meshSettings.extractTextures ? 1u : 0u;
    const u8 mExtractMaterials = desc.meshSettings.extractMaterials ? 1u : 0u;
    const u8 mGenerateCollisions = desc.meshSettings.generateCollisions ? 1u : 0u;
    const u8 mImportAnimations = desc.meshSettings.importAnimations ? 1u : 0u;
    const u8 mCombineMeshes = desc.meshSettings.combineMeshes ? 1u : 0u;
    const u8 mPreserveNodeInstancing = desc.meshSettings.preserveNodeInstancing ? 1u : 0u;
    ok = ok && WriteBytes(f, &mGenNormals,  sizeof(mGenNormals));
    ok = ok && WriteBytes(f, &mGenTangents, sizeof(mGenTangents));
    ok = ok && WriteBytes(f, &mJoinVerts,   sizeof(mJoinVerts));
    ok = ok && WriteBytes(f, &mOptimize,    sizeof(mOptimize));
    ok = ok && WriteBytes(f, &mExtractTextures, sizeof(mExtractTextures));
    ok = ok && WriteBytes(f, &mExtractMaterials, sizeof(mExtractMaterials));
    ok = ok && WriteBytes(f, &mGenerateCollisions, sizeof(mGenerateCollisions));
    ok = ok && WriteBytes(f, &mImportAnimations, sizeof(mImportAnimations));
    ok = ok && WriteBytes(f, &mCombineMeshes, sizeof(mCombineMeshes));
    ok = ok && WriteBytes(f, &mPreserveNodeInstancing, sizeof(mPreserveNodeInstancing));
    ok = ok && WriteBytes(f, &desc.meshSettings.scaleFactor, sizeof(desc.meshSettings.scaleFactor));

    for (u32 i = 0u; i < depCount; ++i)
    {
        ok = ok && WriteBytes(f, &desc.dependencies[i].high, sizeof(u64));
        ok = ok && WriteBytes(f, &desc.dependencies[i].low,  sizeof(u64));
    }

    if (srcLen > 0u) { ok = ok && WriteBytes(f, desc.sourcePath,  srcLen); }
    if (rtLen  > 0u) { ok = ok && WriteBytes(f, desc.runtimePath, rtLen);  }

    const std::vector<MeshLOD> lods = BuildEffectiveMeshLodsForWrite(desc);
    const u32 lodCount = static_cast<u32>(lods.size());
    ok = ok && WriteBytes(f, &lodCount, sizeof(lodCount));
    for (u32 i = 0u; i < lodCount; ++i)
    {
        const MeshLOD& lod = lods[i];
        ok = ok && WriteBytes(f, &lod.mesh.high, sizeof(lod.mesh.high));
        ok = ok && WriteBytes(f, &lod.mesh.low, sizeof(lod.mesh.low));
        ok = ok && WriteBytes(f, &lod.vertexCount, sizeof(lod.vertexCount));
        ok = ok && WriteBytes(f, &lod.indexCount, sizeof(lod.indexCount));
        ok = ok && WriteBytes(f, &lod.distance, sizeof(lod.distance));
        ok = ok && WriteBytes(f, &lod.screenSize, sizeof(lod.screenSize));
    }

    return ok;
}

/// @brief Reads all descriptor fields from `f` into `desc`.
[[nodiscard]] bool ReadDescriptorBody(FILE* f, AssetDescriptor& desc, u32 version)
{
    bool ok = true;

    ok = ok && ReadBytes(f, &desc.assetId.high, sizeof(desc.assetId.high));
    ok = ok && ReadBytes(f, &desc.assetId.low,  sizeof(desc.assetId.low));

    u32 assetTypeRaw = 0u;
    ok = ok && ReadBytes(f, &assetTypeRaw, sizeof(assetTypeRaw));
    desc.assetType = static_cast<GenaAssetType>(assetTypeRaw);

    ok = ok && ReadBytes(f, &desc.sourceHash,     sizeof(desc.sourceHash));
    ok = ok && ReadBytes(f, &desc.lastImportTime, sizeof(desc.lastImportTime));

    u32 depCount = 0u;
    ok = ok && ReadBytes(f, &depCount, sizeof(depCount));

    u32 srcLen = 0u;
    u32 rtLen  = 0u;
    ok = ok && ReadBytes(f, &srcLen, sizeof(srcLen));
    ok = ok && ReadBytes(f, &rtLen,  sizeof(rtLen));

    if (!ok
        || depCount > kMaxAssetDependencies
        || srcLen   >= static_cast<u32>(sizeof(desc.sourcePath))
        || rtLen    >= static_cast<u32>(sizeof(desc.runtimePath)))
    {
        return false;
    }

    u8 texGenMips = 0u, texSrgb = 0u, texFlipV = 0u, texPad = 0u;
    ok = ok && ReadBytes(f, &texGenMips,  sizeof(texGenMips));
    ok = ok && ReadBytes(f, &texSrgb,     sizeof(texSrgb));
    ok = ok && ReadBytes(f, &texFlipV,    sizeof(texFlipV));
    ok = ok && ReadBytes(f, &texPad,      sizeof(texPad));
    ok = ok && ReadBytes(f, &desc.textureSettings.maxWidth,  sizeof(desc.textureSettings.maxWidth));
    ok = ok && ReadBytes(f, &desc.textureSettings.maxHeight, sizeof(desc.textureSettings.maxHeight));
    desc.textureSettings.generateMips   = (texGenMips != 0u);
    desc.textureSettings.srgb           = (texSrgb    != 0u);
    desc.textureSettings.flipVertically  = (texFlipV   != 0u);

    u8 mGenNormals = 0u, mGenTangents = 0u, mJoinVerts = 0u, mOptimize = 0u;
    u8 mExtractTextures = 1u, mExtractMaterials = 1u, mGenerateCollisions = 0u;
    u8 mImportAnimations = 1u, mCombineMeshes = 1u, mPreserveNodeInstancing = 0u;
    ok = ok && ReadBytes(f, &mGenNormals,  sizeof(mGenNormals));
    ok = ok && ReadBytes(f, &mGenTangents, sizeof(mGenTangents));
    ok = ok && ReadBytes(f, &mJoinVerts,   sizeof(mJoinVerts));
    ok = ok && ReadBytes(f, &mOptimize,    sizeof(mOptimize));
    if (version >= 2u)
    {
        ok = ok && ReadBytes(f, &mExtractTextures, sizeof(mExtractTextures));
        ok = ok && ReadBytes(f, &mExtractMaterials, sizeof(mExtractMaterials));
        ok = ok && ReadBytes(f, &mGenerateCollisions, sizeof(mGenerateCollisions));
        ok = ok && ReadBytes(f, &mImportAnimations, sizeof(mImportAnimations));
        ok = ok && ReadBytes(f, &mCombineMeshes, sizeof(mCombineMeshes));
        ok = ok && ReadBytes(f, &mPreserveNodeInstancing, sizeof(mPreserveNodeInstancing));
    }
    ok = ok && ReadBytes(f, &desc.meshSettings.scaleFactor, sizeof(desc.meshSettings.scaleFactor));
    desc.meshSettings.generateNormals    = (mGenNormals  != 0u);
    desc.meshSettings.generateTangents   = (mGenTangents != 0u);
    desc.meshSettings.joinIdenticalVerts  = (mJoinVerts   != 0u);
    desc.meshSettings.optimizeMeshes     = (mOptimize    != 0u);
    desc.meshSettings.extractTextures = (mExtractTextures != 0u);
    desc.meshSettings.extractMaterials = (mExtractMaterials != 0u);
    desc.meshSettings.generateCollisions = (mGenerateCollisions != 0u);
    desc.meshSettings.importAnimations = (mImportAnimations != 0u);
    desc.meshSettings.combineMeshes = (mCombineMeshes != 0u);
    desc.meshSettings.preserveNodeInstancing = (mPreserveNodeInstancing != 0u);

    desc.dependencyCount = depCount;
    for (u32 i = 0u; i < depCount; ++i)
    {
        ok = ok && ReadBytes(f, &desc.dependencies[i].high, sizeof(u64));
        ok = ok && ReadBytes(f, &desc.dependencies[i].low,  sizeof(u64));
    }

    if (srcLen > 0u) { ok = ok && ReadBytes(f, desc.sourcePath,  srcLen); }
    desc.sourcePath[srcLen] = '\0';

    if (rtLen > 0u) { ok = ok && ReadBytes(f, desc.runtimePath, rtLen); }
    desc.runtimePath[rtLen] = '\0';

    desc.lods.clear();
    if (version >= 3u)
    {
        u32 lodCount = 0u;
        ok = ok && ReadBytes(f, &lodCount, sizeof(lodCount));
        if (!ok || lodCount > kMaxSerializedMeshLods)
        {
            return false;
        }

        desc.lods.reserve(lodCount);
        for (u32 i = 0u; i < lodCount; ++i)
        {
            MeshLOD lod{};
            ok = ok && ReadBytes(f, &lod.mesh.high, sizeof(lod.mesh.high));
            ok = ok && ReadBytes(f, &lod.mesh.low, sizeof(lod.mesh.low));
            ok = ok && ReadBytes(f, &lod.vertexCount, sizeof(lod.vertexCount));
            ok = ok && ReadBytes(f, &lod.indexCount, sizeof(lod.indexCount));
            ok = ok && ReadBytes(f, &lod.distance, sizeof(lod.distance));
            ok = ok && ReadBytes(f, &lod.screenSize, sizeof(lod.screenSize));
            desc.lods.push_back(lod);
        }
    }

    EnsureLoadedMeshLods(desc);

    return ok;
}

// ── Path Helpers (directory scanning) ─────────────────────────────────────────

/// @brief Returns true if path ends with ".genasset" (case-insensitive).
[[nodiscard]] bool IsGenassetFile(const char* name)
{
    static constexpr const char kExt[]  = ".genasset";
    static constexpr usize      kExtLen = sizeof(kExt) - 1u;

    const usize nameLen = std::strlen(name);
    if (nameLen < kExtLen)
    {
        return false;
    }

    const char* tail = name + nameLen - kExtLen;
    for (usize i = 0u; i < kExtLen; ++i)
    {
        char a = tail[i];
        char b = kExt[i];
        if (a >= 'A' && a <= 'Z') { a = static_cast<char>(a + 32); }
        if (b >= 'A' && b <= 'Z') { b = static_cast<char>(b + 32); }
        if (a != b) { return false; }
    }
    return true;
}

} // anonymous namespace

// ── AssetDatabase ─────────────────────────────────────────────────────────────

AssetDatabase::AssetDatabase(Core::Memory::Allocator* allocator)
    : m_allocator(allocator)
    , m_descriptors(allocator)
    , m_byIdHash(allocator)
    , m_byPathHash(allocator)
{
    GEN_ASSERT(allocator != nullptr, "AssetDatabase — allocator must not be null");
}

AssetDatabase::~AssetDatabase()
{
    Shutdown();
}

// ── Lifecycle ─────────────────────────────────────────────────────────────────

void AssetDatabase::Initialize()
{
    GEN_ASSERT(!m_initialized, "AssetDatabase::Initialize called twice");

    m_descriptors.Reserve(256u);
    m_byIdHash.Reserve(256u);
    m_byPathHash.Reserve(256u);

    m_initialized = true;
    GEN_LOG_INFO(kLogCategory, "[AssetDatabase] Initialized");
}

void AssetDatabase::Shutdown()
{
    if (!m_initialized)
    {
        return;
    }
    m_initialized = false;
    GEN_LOG_INFO(kLogCategory, "[AssetDatabase] Shutdown (%u descriptors released)",
                 static_cast<u32>(m_descriptors.Size()));
}

// ── Key Helpers ───────────────────────────────────────────────────────────────

u64 AssetDatabase::MakeIdKey(AssetID id)
{
    // XOR-fold the 128-bit ID down to 64 bits then mix.
    return MixHash64(id.high ^ MixHash64(id.low));
}

u64 AssetDatabase::MakePathKey(StringView sourcePath)
{
    return Fnv1aHash(sourcePath.Data(), sourcePath.Length());
}

// ── Registration ──────────────────────────────────────────────────────────────

void AssetDatabase::RegisterDescriptor(const AssetDescriptor& desc)
{
    GEN_ASSERT(m_initialized, "AssetDatabase::RegisterDescriptor — not initialized");
    GEN_ASSERT(desc.assetId.IsValid(), "AssetDatabase::RegisterDescriptor — invalid AssetID");

    const u64 idKey   = MakeIdKey(desc.assetId);
    const u64 pathKey = MakePathKey(StringView(desc.sourcePath, std::strlen(desc.sourcePath)));

    // Update existing entry if the ID already exists.
    u32* existingIdx = m_byIdHash.Find(idKey);
    if (existingIdx != nullptr)
    {
        const u32 idx = *existingIdx;

        // Remove old path key if the source path changed.
        const u64 oldPathKey = MakePathKey(
            StringView(m_descriptors[idx].sourcePath,
                       std::strlen(m_descriptors[idx].sourcePath)));
        if (oldPathKey != pathKey)
        {
            m_byPathHash.Remove(oldPathKey);
        }

        m_descriptors[idx] = desc;
        m_byPathHash.Insert(pathKey, idx);
        return;
    }

    // New entry.
    const u32 newIdx = static_cast<u32>(m_descriptors.Size());
    m_descriptors.PushBack(desc);
    m_byIdHash.Insert(idKey, newIdx);
    m_byPathHash.Insert(pathKey, newIdx);
}

void AssetDatabase::RemoveAsset(AssetID id)
{
    GEN_ASSERT(m_initialized, "AssetDatabase::RemoveAsset — not initialized");

    const u64 idKey = MakeIdKey(id);
    u32* idxPtr = m_byIdHash.Find(idKey);
    if (idxPtr == nullptr)
    {
        return; // Not found — no-op.
    }

    const u32 removeIdx = *idxPtr;
    const u32 lastIdx   = static_cast<u32>(m_descriptors.Size()) - 1u;

    // Remove path hash for the entry being deleted.
    const u64 removePathKey = MakePathKey(
        StringView(m_descriptors[removeIdx].sourcePath,
                   std::strlen(m_descriptors[removeIdx].sourcePath)));
    m_byIdHash.Remove(idKey);
    m_byPathHash.Remove(removePathKey);

    if (removeIdx != lastIdx)
    {
        // Swap with the last element.
        const AssetDescriptor& last = m_descriptors[lastIdx];

        // Remove the last element's hash map entries before the swap.
        const u64 lastIdKey   = MakeIdKey(last.assetId);
        const u64 lastPathKey = MakePathKey(
            StringView(last.sourcePath, std::strlen(last.sourcePath)));
        m_byIdHash.Remove(lastIdKey);
        m_byPathHash.Remove(lastPathKey);

        // Overwrite the removed slot.
        m_descriptors[removeIdx] = last;

        // Re-insert with the updated index.
        m_byIdHash.Insert(lastIdKey, removeIdx);
        m_byPathHash.Insert(lastPathKey, removeIdx);
    }

    m_descriptors.PopBack();
}

// ── Queries ───────────────────────────────────────────────────────────────────

const AssetDescriptor* AssetDatabase::FindByID(AssetID id) const
{
    if (!id.IsValid())
    {
        return nullptr;
    }

    const u64  idKey  = MakeIdKey(id);
    const u32* idxPtr = m_byIdHash.Find(idKey);
    if (idxPtr == nullptr)
    {
        return nullptr;
    }

    return &m_descriptors[*idxPtr];
}

const AssetDescriptor* AssetDatabase::FindBySourcePath(StringView sourcePath) const
{
    if (sourcePath.IsEmpty())
    {
        return nullptr;
    }

    const u64  pathKey = MakePathKey(sourcePath);
    const u32* idxPtr  = m_byPathHash.Find(pathKey);
    if (idxPtr == nullptr)
    {
        return nullptr;
    }

    return &m_descriptors[*idxPtr];
}

// ── Iteration ─────────────────────────────────────────────────────────────────

u32 AssetDatabase::GetDescriptorCount() const
{
    return static_cast<u32>(m_descriptors.Size());
}

u32 AssetDatabase::GetDescriptorsInDirectory(StringView dirPrefix,
                                              const AssetDescriptor** outDescs,
                                              u32 maxCount) const
{
    if (outDescs == nullptr || maxCount == 0u || dirPrefix.IsEmpty())
    {
        return 0u;
    }

    u32 written = 0u;
    const usize prefixLen = dirPrefix.Length();

    for (usize i = 0u; i < m_descriptors.Size() && written < maxCount; ++i)
    {
        const AssetDescriptor& desc = m_descriptors[i];
        const usize srcLen = std::strlen(desc.sourcePath);

        if (srcLen < prefixLen)
        {
            continue;
        }

        // Case-sensitive prefix match.
        if (std::strncmp(desc.sourcePath, dirPrefix.Data(), prefixLen) == 0)
        {
            // Must be followed by a separator or end-of-string so we don't
            // accidentally match "Assets/Meshes2" when asking for "Assets/Meshes".
            const bool atEnd = (srcLen == prefixLen);
            const bool hasSep = (desc.sourcePath[prefixLen] == '/'
                                 || desc.sourcePath[prefixLen] == '\\');
            if (atEnd || hasSep)
            {
                outDescs[written++] = &desc;
            }
        }
    }

    return written;
}

// ── Discovery: ScanDirectory ──────────────────────────────────────────────────

void AssetDatabase::ScanDirectory(StringView assetRoot)
{
    GEN_ASSERT(m_initialized, "AssetDatabase::ScanDirectory — not initialized");

    if (assetRoot.IsEmpty())
    {
        GEN_LOG_WARN(kLogCategory, "[AssetDatabase] ScanDirectory: empty assetRoot");
        return;
    }

    char rootBuf[1024];
    const usize copyLen = (assetRoot.Length() < sizeof(rootBuf) - 1u)
                            ? assetRoot.Length()
                            : sizeof(rootBuf) - 1u;
    std::memcpy(rootBuf, assetRoot.Data(), copyLen);
    rootBuf[copyLen] = '\0';

    // Trim trailing separator for consistent path building.
    usize rootLen = copyLen;
    while (rootLen > 0u && (rootBuf[rootLen - 1u] == '/' || rootBuf[rootLen - 1u] == '\\'))
    {
        rootBuf[--rootLen] = '\0';
    }

    GEN_LOG_INFO(kLogCategory, "[AssetDatabase] Scanning '%s' for .genasset files...", rootBuf);
    ScanDirectoryRecursive(rootBuf);
    GEN_LOG_INFO(kLogCategory, "[AssetDatabase] Scan complete. Total descriptors: %u",
                 GetDescriptorCount());
}

void AssetDatabase::ScanDirectoryRecursive(const char* absDir)
{
#ifdef _WIN32
    char searchPattern[1024];
    std::snprintf(searchPattern, sizeof(searchPattern), "%s\\*", absDir);

    WIN32_FIND_DATAA findData{};
    HANDLE handle = ::FindFirstFileA(searchPattern, &findData);
    if (handle == INVALID_HANDLE_VALUE)
    {
        return;
    }

    do
    {
        // Skip . and ..
        if (std::strcmp(findData.cFileName, ".")  == 0 ||
            std::strcmp(findData.cFileName, "..") == 0)
        {
            continue;
        }

        // Skip hidden files and system directories.
        if (findData.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN)
        {
            continue;
        }

        char childPath[1024];
        std::snprintf(childPath, sizeof(childPath), "%s\\%s", absDir, findData.cFileName);

        if (findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            ScanDirectoryRecursive(childPath);
        }
        else if (IsGenassetFile(findData.cFileName))
        {
            // Replace backslashes with forward slashes for engine-standard paths.
            for (char* p = childPath; *p != '\0'; ++p)
            {
                if (*p == '\\') { *p = '/'; }
            }

            auto result = LoadDescriptor(StringView(childPath, std::strlen(childPath)));
            if (result.IsOk())
            {
                RegisterDescriptor(result.Value());
            }
            else
            {
                GEN_LOG_WARN(kLogCategory,
                             "[AssetDatabase] Failed to load sidecar '%s' (error %u)",
                             childPath, static_cast<u32>(result.Error()));
            }
        }
    }
    while (::FindNextFileA(handle, &findData));

    ::FindClose(handle);
#else
    GEN_LOG_WARN(kLogCategory,
                 "[AssetDatabase] ScanDirectoryRecursive: no platform implementation "
                 "for non-Windows targets (dir='%s')", absDir);
#endif
}

// ── Rebuild Indexes ───────────────────────────────────────────────────────────

void AssetDatabase::RebuildIndexes()
{
    // Clear existing maps and rebuild from the flat descriptor array.
    // Used after bulk load operations.
    for (usize i = 0u; i < m_descriptors.Size(); ++i)
    {
        const AssetDescriptor& desc = m_descriptors[i];
        const u64 idKey   = MakeIdKey(desc.assetId);
        const u64 pathKey = MakePathKey(
            StringView(desc.sourcePath, std::strlen(desc.sourcePath)));
        m_byIdHash.Insert(idKey,   static_cast<u32>(i));
        m_byPathHash.Insert(pathKey, static_cast<u32>(i));
    }
}

// ── Persistence ───────────────────────────────────────────────────────────────

Result<void, AssetDatabaseError> AssetDatabase::Save(StringView dbPath) const
{
    GEN_ASSERT(m_initialized, "AssetDatabase::Save — not initialized");

    if (dbPath.IsEmpty())
    {
        return Result<void, AssetDatabaseError>::Err(AssetDatabaseError::InvalidPath);
    }

    char pathBuf[1024];
    const usize copyLen = (dbPath.Length() < sizeof(pathBuf) - 1u)
                            ? dbPath.Length()
                            : sizeof(pathBuf) - 1u;
    std::memcpy(pathBuf, dbPath.Data(), copyLen);
    pathBuf[copyLen] = '\0';

    FILE* f = std::fopen(pathBuf, "wb");
    if (!f)
    {
        GEN_LOG_ERROR(kLogCategory, "[AssetDatabase] Save: cannot open '%s' for write", pathBuf);
        return Result<void, AssetDatabaseError>::Err(AssetDatabaseError::FileWriteFailed);
    }

    bool ok = true;

    // Header
    ok = ok && WriteBytes(f, kGndbMagic,    sizeof(kGndbMagic));
    ok = ok && WriteBytes(f, &kGndbVersion, sizeof(kGndbVersion));
    const u32 count    = static_cast<u32>(m_descriptors.Size());
    ok = ok && WriteBytes(f, &count,        sizeof(count));
    const u32 reserved = 0u;
    ok = ok && WriteBytes(f, &reserved,     sizeof(reserved));

    // Descriptor bodies
    for (u32 i = 0u; i < count; ++i)
    {
        ok = ok && WriteDescriptorBody(f, m_descriptors[i]);
    }

    std::fclose(f);

    if (!ok)
    {
        GEN_LOG_ERROR(kLogCategory, "[AssetDatabase] Save: write error on '%s'", pathBuf);
        return Result<void, AssetDatabaseError>::Err(AssetDatabaseError::FileWriteFailed);
    }

    GEN_LOG_INFO(kLogCategory, "[AssetDatabase] Saved %u descriptors to '%s'", count, pathBuf);
    return Result<void, AssetDatabaseError>::Ok();
}

Result<void, AssetDatabaseError> AssetDatabase::Load(StringView dbPath)
{
    GEN_ASSERT(m_initialized, "AssetDatabase::Load — not initialized");

    if (dbPath.IsEmpty())
    {
        return Result<void, AssetDatabaseError>::Err(AssetDatabaseError::InvalidPath);
    }

    char pathBuf[1024];
    const usize copyLen = (dbPath.Length() < sizeof(pathBuf) - 1u)
                            ? dbPath.Length()
                            : sizeof(pathBuf) - 1u;
    std::memcpy(pathBuf, dbPath.Data(), copyLen);
    pathBuf[copyLen] = '\0';

    FILE* f = std::fopen(pathBuf, "rb");
    if (!f)
    {
        // Not an error if the DB doesn't exist yet (first run).
        GEN_LOG_INFO(kLogCategory, "[AssetDatabase] No database found at '%s' — starting fresh",
                     pathBuf);
        return Result<void, AssetDatabaseError>::Ok();
    }

    // Header
    char magic[4] = {};
    bool ok = ReadBytes(f, magic, sizeof(magic));
    if (!ok || std::memcmp(magic, kGndbMagic, sizeof(kGndbMagic)) != 0)
    {
        std::fclose(f);
        GEN_LOG_WARN(kLogCategory, "[AssetDatabase] Load: invalid magic in '%s'", pathBuf);
        return Result<void, AssetDatabaseError>::Err(AssetDatabaseError::InvalidMagic);
    }

    u32 version = 0u;
    ok = ok && ReadBytes(f, &version, sizeof(version));
    if (!ok || version > kGndbVersion)
    {
        std::fclose(f);
        GEN_LOG_WARN(kLogCategory, "[AssetDatabase] Load: unsupported version %u in '%s'",
                     version, pathBuf);
        return Result<void, AssetDatabaseError>::Err(AssetDatabaseError::UnsupportedVersion);
    }

    u32 count    = 0u;
    u32 reserved = 0u;
    ok = ok && ReadBytes(f, &count,    sizeof(count));
    ok = ok && ReadBytes(f, &reserved, sizeof(reserved));

    if (!ok)
    {
        std::fclose(f);
        return Result<void, AssetDatabaseError>::Err(AssetDatabaseError::CorruptData);
    }

    // Sanity limit: refuse to load absurd counts.
    static constexpr u32 kMaxLoadCount = 65536u;
    if (count > kMaxLoadCount)
    {
        std::fclose(f);
        GEN_LOG_WARN(kLogCategory,
                     "[AssetDatabase] Load: unreasonable descriptor count %u in '%s'",
                     count, pathBuf);
        return Result<void, AssetDatabaseError>::Err(AssetDatabaseError::CorruptData);
    }

    u32 loaded  = 0u;
    u32 skipped = 0u;

    for (u32 i = 0u; i < count; ++i)
    {
        AssetDescriptor desc{};
        if (!ReadDescriptorBody(f, desc, version))
        {
            std::fclose(f);
            GEN_LOG_WARN(kLogCategory,
                         "[AssetDatabase] Load: truncated record at index %u in '%s'",
                         i, pathBuf);
            return Result<void, AssetDatabaseError>::Err(AssetDatabaseError::CorruptData);
        }

        // Skip duplicate IDs (prefer entries already in memory, e.g. from ScanDirectory).
        if (FindByID(desc.assetId) == nullptr)
        {
            RegisterDescriptor(desc);
            ++loaded;
        }
        else
        {
            ++skipped;
        }
    }

    std::fclose(f);

    GEN_LOG_INFO(kLogCategory,
                 "[AssetDatabase] Loaded '%s': %u loaded, %u skipped (duplicate IDs)",
                 pathBuf, loaded, skipped);
    return Result<void, AssetDatabaseError>::Ok();
}

} // namespace Genesis::Asset
