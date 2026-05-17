/// @file AssetDescriptor.cpp
/// @brief Implementation of .genasset sidecar file serialization and asset
///        cache-validity checking.

#include <Genesis/Asset/AssetDescriptor.h>

#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Containers/Hash.h>
#include <Genesis/Core/Log/Log.h>

#include <cstring>
#include <cstdio>
#include <ctime>

namespace Genesis::Asset
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Asset;
static constexpr u32 kMaxSerializedMeshLods = 16u;

// ── I/O Helpers ───────────────────────────────────────────────────────────────

/// @brief Writes exactly `size` bytes from `data` to `f`.
/// @return true on success.
[[nodiscard]] bool WriteField(FILE* f, const void* data, usize size)
{
    return std::fwrite(data, 1u, size, f) == size;
}

/// @brief Reads exactly `size` bytes from `f` into `data`.
/// @return true on success.
[[nodiscard]] bool ReadField(FILE* f, void* data, usize size)
{
    return std::fread(data, 1u, size, f) == size;
}

// ── Path Helpers ──────────────────────────────────────────────────────────────

/// @brief Builds an absolute path by joining a root and a relative segment.
/// @param root    Project root (not null-terminated StringView).
/// @param rel     Relative path (null-terminated C string).
/// @param outBuf  Destination buffer.
/// @param bufSize Size of destination buffer.
/// @return true if the result fits in the buffer.
[[nodiscard]] bool BuildAbsPath(StringView root, const char* rel,
                                char* outBuf, usize bufSize)
{
    const usize rootLen = root.Length();
    const usize relLen  = std::strlen(rel);

    // root + '/' + rel + '\0'
    if (rootLen + 1u + relLen + 1u > bufSize)
    {
        return false;
    }

    std::memcpy(outBuf, root.Data(), rootLen);
    outBuf[rootLen] = '/';
    std::memcpy(outBuf + rootLen + 1u, rel, relLen + 1u); // include null
    return true;
}

[[nodiscard]] static std::vector<MeshLOD> BuildEffectiveMeshLodsForSave(const AssetDescriptor& desc)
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

} // anonymous namespace

// ── HashSourceFile ─────────────────────────────────────────────────────────────

u64 HashSourceFile(StringView absPath)
{
    if (absPath.IsEmpty())
    {
        return 0u;
    }

    // Copy to null-terminated buffer for fopen.
    char pathBuf[1024];
    const usize copyLen = (absPath.Length() < sizeof(pathBuf) - 1u)
                            ? absPath.Length()
                            : sizeof(pathBuf) - 1u;
    std::memcpy(pathBuf, absPath.Data(), copyLen);
    pathBuf[copyLen] = '\0';

    FILE* f = std::fopen(pathBuf, "rb");
    if (!f)
    {
        return 0u;
    }

    u64 hash = kFnv1aOffsetBasis;
    u8 buf[4096];

    while (true)
    {
        const usize bytesRead = std::fread(buf, 1u, sizeof(buf), f);
        if (bytesRead == 0u)
        {
            break;
        }
        for (usize i = 0u; i < bytesRead; ++i)
        {
            hash ^= static_cast<u64>(buf[i]);
            hash *= kFnv1aPrime;
        }
    }

    std::fclose(f);
    return hash;
}

// ── DeriveSidecarPath ──────────────────────────────────────────────────────────

usize DeriveSidecarPath(StringView sourcePath, char* outBuf, usize bufSize)
{
    static constexpr const char kSuffix[] = ".genasset";
    static constexpr usize kSuffixLen = sizeof(kSuffix) - 1u; // exclude null

    if (sourcePath.IsEmpty() || outBuf == nullptr)
    {
        return 0u;
    }

    const usize srcLen  = sourcePath.Length();
    const usize total   = srcLen + kSuffixLen; // output length without null
    if (total + 1u > bufSize)
    {
        return 0u;
    }

    std::memcpy(outBuf, sourcePath.Data(), srcLen);
    std::memcpy(outBuf + srcLen, kSuffix, kSuffixLen);
    outBuf[total] = '\0';
    return total;
}

// ── AssetDescriptor::NeedsReimport ─────────────────────────────────────────────

bool AssetDescriptor::NeedsReimport(StringView projectRoot) const
{
    if (projectRoot.IsEmpty())
    {
        return true;
    }

    char absRuntime[1024];
    if (!BuildAbsPath(projectRoot, runtimePath, absRuntime, sizeof(absRuntime)))
    {
        GEN_ASSERT(false, "AssetDescriptor::NeedsReimport — runtime path too long");
        return true;
    }

    // If the cached .gena file does not exist, we always need an import.
    FILE* runtimeFile = std::fopen(absRuntime, "rb");
    if (!runtimeFile) [[unlikely]]
    {
        return true;
    }
    std::fclose(runtimeFile);

    char absSource[1024];
    if (!BuildAbsPath(projectRoot, sourcePath, absSource, sizeof(absSource)))
    {
        GEN_ASSERT(false, "AssetDescriptor::NeedsReimport — source path too long");
        return true;
    }

    // Hash source file and compare with stored hash.
    const u64 currentHash = HashSourceFile(StringView(absSource, std::strlen(absSource)));
    return currentHash != sourceHash;
}

// ── SaveDescriptor ─────────────────────────────────────────────────────────────

Result<void, AssetDescriptorError> SaveDescriptor(const AssetDescriptor& desc,
                                                   StringView sidecarPath)
{
    if (sidecarPath.IsEmpty())
    {
        return Result<void, AssetDescriptorError>::Err(AssetDescriptorError::InvalidPath);
    }

    char pathBuf[1024];
    const usize copyLen = (sidecarPath.Length() < sizeof(pathBuf) - 1u)
                            ? sidecarPath.Length()
                            : sizeof(pathBuf) - 1u;
    std::memcpy(pathBuf, sidecarPath.Data(), copyLen);
    pathBuf[copyLen] = '\0';

    FILE* f = std::fopen(pathBuf, "wb");
    if (!f)
    {
        GEN_LOG_ERROR(kLogCategory, "[AssetDescriptor] SaveDescriptor: cannot open '%s' for write",
                      pathBuf);
        return Result<void, AssetDescriptorError>::Err(AssetDescriptorError::FileWriteFailed);
    }

    bool ok = true;

    // ── Header ─────────────────────────────────────────────────────────────
    ok = ok && WriteField(f, kGnasMagic, sizeof(kGnasMagic));
    ok = ok && WriteField(f, &kGnasVersion, sizeof(kGnasVersion));
    const u64 headerReserved = 0u;
    ok = ok && WriteField(f, &headerReserved, sizeof(headerReserved));

    // ── Body ───────────────────────────────────────────────────────────────
    ok = ok && WriteField(f, &desc.assetId.high, sizeof(desc.assetId.high));
    ok = ok && WriteField(f, &desc.assetId.low,  sizeof(desc.assetId.low));

    const u32 assetTypeRaw = static_cast<u32>(desc.assetType);
    ok = ok && WriteField(f, &assetTypeRaw, sizeof(assetTypeRaw));
    ok = ok && WriteField(f, &desc.sourceHash,     sizeof(desc.sourceHash));
    ok = ok && WriteField(f, &desc.lastImportTime, sizeof(desc.lastImportTime));

    GEN_ASSERT(desc.dependencyCount <= kMaxAssetDependencies,
               "AssetDescriptor::SaveDescriptor — dependencyCount exceeds max");

    const u32 depCount = (desc.dependencyCount <= kMaxAssetDependencies)
                           ? desc.dependencyCount
                           : kMaxAssetDependencies;
    ok = ok && WriteField(f, &depCount, sizeof(depCount));

    const u32 sourcePathLen  = static_cast<u32>(std::strlen(desc.sourcePath));
    const u32 runtimePathLen = static_cast<u32>(std::strlen(desc.runtimePath));
    ok = ok && WriteField(f, &sourcePathLen,  sizeof(sourcePathLen));
    ok = ok && WriteField(f, &runtimePathLen, sizeof(runtimePathLen));

    // Texture import settings
    const u8 texGenMips  = desc.textureSettings.generateMips   ? 1u : 0u;
    const u8 texSrgb     = desc.textureSettings.srgb           ? 1u : 0u;
    const u8 texFlipV    = desc.textureSettings.flipVertically  ? 1u : 0u;
    const u8 texPad      = 0u;
    ok = ok && WriteField(f, &texGenMips,  sizeof(texGenMips));
    ok = ok && WriteField(f, &texSrgb,     sizeof(texSrgb));
    ok = ok && WriteField(f, &texFlipV,    sizeof(texFlipV));
    ok = ok && WriteField(f, &texPad,      sizeof(texPad));
    ok = ok && WriteField(f, &desc.textureSettings.maxWidth,  sizeof(desc.textureSettings.maxWidth));
    ok = ok && WriteField(f, &desc.textureSettings.maxHeight, sizeof(desc.textureSettings.maxHeight));

    // Mesh import settings
    const u8 meshGenNormals  = desc.meshSettings.generateNormals   ? 1u : 0u;
    const u8 meshGenTangents = desc.meshSettings.generateTangents  ? 1u : 0u;
    const u8 meshJoinVerts   = desc.meshSettings.joinIdenticalVerts ? 1u : 0u;
    const u8 meshOptimize    = desc.meshSettings.optimizeMeshes    ? 1u : 0u;
    const u8 meshExtractTextures = desc.meshSettings.extractTextures ? 1u : 0u;
    const u8 meshExtractMaterials = desc.meshSettings.extractMaterials ? 1u : 0u;
    const u8 meshGenerateCollisions = desc.meshSettings.generateCollisions ? 1u : 0u;
    const u8 meshImportAnimations = desc.meshSettings.importAnimations ? 1u : 0u;
    const u8 meshCombineMeshes = desc.meshSettings.combineMeshes ? 1u : 0u;
    const u8 meshPreserveNodeInstancing = desc.meshSettings.preserveNodeInstancing ? 1u : 0u;
    ok = ok && WriteField(f, &meshGenNormals,  sizeof(meshGenNormals));
    ok = ok && WriteField(f, &meshGenTangents, sizeof(meshGenTangents));
    ok = ok && WriteField(f, &meshJoinVerts,   sizeof(meshJoinVerts));
    ok = ok && WriteField(f, &meshOptimize,    sizeof(meshOptimize));
    ok = ok && WriteField(f, &meshExtractTextures, sizeof(meshExtractTextures));
    ok = ok && WriteField(f, &meshExtractMaterials, sizeof(meshExtractMaterials));
    ok = ok && WriteField(f, &meshGenerateCollisions, sizeof(meshGenerateCollisions));
    ok = ok && WriteField(f, &meshImportAnimations, sizeof(meshImportAnimations));
    ok = ok && WriteField(f, &meshCombineMeshes, sizeof(meshCombineMeshes));
    ok = ok && WriteField(f, &meshPreserveNodeInstancing, sizeof(meshPreserveNodeInstancing));
    ok = ok && WriteField(f, &desc.meshSettings.scaleFactor, sizeof(desc.meshSettings.scaleFactor));

    // ── Variable-length: dependencies ─────────────────────────────────────
    for (u32 i = 0u; i < depCount; ++i)
    {
        ok = ok && WriteField(f, &desc.dependencies[i].high, sizeof(u64));
        ok = ok && WriteField(f, &desc.dependencies[i].low,  sizeof(u64));
    }

    // ── Variable-length: paths (no null terminators stored) ───────────────
    if (sourcePathLen > 0u)
    {
        ok = ok && WriteField(f, desc.sourcePath, sourcePathLen);
    }
    if (runtimePathLen > 0u)
    {
        ok = ok && WriteField(f, desc.runtimePath, runtimePathLen);
    }

    const std::vector<MeshLOD> lodsToWrite = BuildEffectiveMeshLodsForSave(desc);
    const u32 lodCount = static_cast<u32>(lodsToWrite.size());
    ok = ok && WriteField(f, &lodCount, sizeof(lodCount));
    for (u32 i = 0u; i < lodCount; ++i)
    {
        const MeshLOD& lod = lodsToWrite[i];
        ok = ok && WriteField(f, &lod.mesh.high, sizeof(lod.mesh.high));
        ok = ok && WriteField(f, &lod.mesh.low, sizeof(lod.mesh.low));
        ok = ok && WriteField(f, &lod.vertexCount, sizeof(lod.vertexCount));
        ok = ok && WriteField(f, &lod.indexCount, sizeof(lod.indexCount));
        ok = ok && WriteField(f, &lod.distance, sizeof(lod.distance));
        ok = ok && WriteField(f, &lod.screenSize, sizeof(lod.screenSize));
    }

    std::fclose(f);

    if (!ok)
    {
        GEN_LOG_ERROR(kLogCategory, "[AssetDescriptor] SaveDescriptor: write error on '%s'",
                      pathBuf);
        return Result<void, AssetDescriptorError>::Err(AssetDescriptorError::FileWriteFailed);
    }

    return Result<void, AssetDescriptorError>::Ok();
}

// ── LoadDescriptor ─────────────────────────────────────────────────────────────

Result<AssetDescriptor, AssetDescriptorError> LoadDescriptor(StringView sidecarPath)
{
    if (sidecarPath.IsEmpty())
    {
        return Result<AssetDescriptor, AssetDescriptorError>::Err(
            AssetDescriptorError::InvalidPath);
    }

    char pathBuf[1024];
    const usize copyLen = (sidecarPath.Length() < sizeof(pathBuf) - 1u)
                            ? sidecarPath.Length()
                            : sizeof(pathBuf) - 1u;
    std::memcpy(pathBuf, sidecarPath.Data(), copyLen);
    pathBuf[copyLen] = '\0';

    FILE* f = std::fopen(pathBuf, "rb");
    if (!f)
    {
        return Result<AssetDescriptor, AssetDescriptorError>::Err(
            AssetDescriptorError::FileNotFound);
    }

    bool ok = true;

    // ── Header ─────────────────────────────────────────────────────────────
    char magic[4] = {};
    ok = ok && ReadField(f, magic, sizeof(magic));
    if (!ok || std::memcmp(magic, kGnasMagic, sizeof(kGnasMagic)) != 0)
    {
        std::fclose(f);
        GEN_LOG_WARN(kLogCategory, "[AssetDescriptor] LoadDescriptor: bad magic in '%s'",
                     pathBuf);
        return Result<AssetDescriptor, AssetDescriptorError>::Err(
            AssetDescriptorError::InvalidMagic);
    }

    u32 version = 0u;
    ok = ok && ReadField(f, &version, sizeof(version));
    if (!ok || version > kGnasVersion)
    {
        std::fclose(f);
        GEN_LOG_WARN(kLogCategory,
                     "[AssetDescriptor] LoadDescriptor: unsupported version %u in '%s'",
                     version, pathBuf);
        return Result<AssetDescriptor, AssetDescriptorError>::Err(
            AssetDescriptorError::UnsupportedVersion);
    }

    u64 headerReserved = 0u;
    ok = ok && ReadField(f, &headerReserved, sizeof(headerReserved));

    // ── Body ───────────────────────────────────────────────────────────────
    AssetDescriptor desc{};

    ok = ok && ReadField(f, &desc.assetId.high, sizeof(desc.assetId.high));
    ok = ok && ReadField(f, &desc.assetId.low,  sizeof(desc.assetId.low));

    u32 assetTypeRaw = 0u;
    ok = ok && ReadField(f, &assetTypeRaw, sizeof(assetTypeRaw));
    desc.assetType = static_cast<GenaAssetType>(assetTypeRaw);

    ok = ok && ReadField(f, &desc.sourceHash,     sizeof(desc.sourceHash));
    ok = ok && ReadField(f, &desc.lastImportTime, sizeof(desc.lastImportTime));

    u32 depCount = 0u;
    ok = ok && ReadField(f, &depCount, sizeof(depCount));

    u32 sourcePathLen  = 0u;
    u32 runtimePathLen = 0u;
    ok = ok && ReadField(f, &sourcePathLen,  sizeof(sourcePathLen));
    ok = ok && ReadField(f, &runtimePathLen, sizeof(runtimePathLen));

    // Sanity checks before reading variable-length data.
    if (!ok
        || depCount      >  kMaxAssetDependencies
        || sourcePathLen  >= static_cast<u32>(sizeof(desc.sourcePath))
        || runtimePathLen >= static_cast<u32>(sizeof(desc.runtimePath)))
    {
        std::fclose(f);
        GEN_LOG_WARN(kLogCategory, "[AssetDescriptor] LoadDescriptor: corrupt data in '%s'",
                     pathBuf);
        return Result<AssetDescriptor, AssetDescriptorError>::Err(
            AssetDescriptorError::CorruptData);
    }

    // Texture import settings
    u8 texGenMips = 0u, texSrgb = 0u, texFlipV = 0u, texPad = 0u;
    ok = ok && ReadField(f, &texGenMips,  sizeof(texGenMips));
    ok = ok && ReadField(f, &texSrgb,     sizeof(texSrgb));
    ok = ok && ReadField(f, &texFlipV,    sizeof(texFlipV));
    ok = ok && ReadField(f, &texPad,      sizeof(texPad));
    ok = ok && ReadField(f, &desc.textureSettings.maxWidth,  sizeof(desc.textureSettings.maxWidth));
    ok = ok && ReadField(f, &desc.textureSettings.maxHeight, sizeof(desc.textureSettings.maxHeight));
    desc.textureSettings.generateMips   = (texGenMips != 0u);
    desc.textureSettings.srgb           = (texSrgb    != 0u);
    desc.textureSettings.flipVertically  = (texFlipV   != 0u);

    // Mesh import settings
    u8 meshGenNormals = 0u, meshGenTangents = 0u, meshJoinVerts = 0u, meshOptimize = 0u;
    u8 meshExtractTextures = 0u, meshExtractMaterials = 0u;
    u8 meshGenerateCollisions = 0u;
    u8 meshImportAnimations = 1u;
    u8 meshCombineMeshes = 1u;
    u8 meshPreserveNodeInstancing = 0u;
    ok = ok && ReadField(f, &meshGenNormals,  sizeof(meshGenNormals));
    ok = ok && ReadField(f, &meshGenTangents, sizeof(meshGenTangents));
    ok = ok && ReadField(f, &meshJoinVerts,   sizeof(meshJoinVerts));
    ok = ok && ReadField(f, &meshOptimize,    sizeof(meshOptimize));
    if (version >= 2u)
    {
        ok = ok && ReadField(f, &meshExtractTextures, sizeof(meshExtractTextures));
        ok = ok && ReadField(f, &meshExtractMaterials, sizeof(meshExtractMaterials));
    }
    if (version >= 3u)
    {
        ok = ok && ReadField(f, &meshGenerateCollisions, sizeof(meshGenerateCollisions));
    }
    if (version >= 4u)
    {
        ok = ok && ReadField(f, &meshImportAnimations, sizeof(meshImportAnimations));
        ok = ok && ReadField(f, &meshCombineMeshes, sizeof(meshCombineMeshes));
        ok = ok && ReadField(f, &meshPreserveNodeInstancing, sizeof(meshPreserveNodeInstancing));
    }
    ok = ok && ReadField(f, &desc.meshSettings.scaleFactor, sizeof(desc.meshSettings.scaleFactor));
    desc.meshSettings.generateNormals    = (meshGenNormals  != 0u);
    desc.meshSettings.generateTangents   = (meshGenTangents != 0u);
    desc.meshSettings.joinIdenticalVerts  = (meshJoinVerts   != 0u);
    desc.meshSettings.optimizeMeshes     = (meshOptimize    != 0u);
    desc.meshSettings.extractTextures    = (meshExtractTextures != 0u);
    desc.meshSettings.extractMaterials   = (meshExtractMaterials != 0u);
    desc.meshSettings.generateCollisions = (meshGenerateCollisions != 0u);
    desc.meshSettings.importAnimations = (meshImportAnimations != 0u);
    desc.meshSettings.combineMeshes = (meshCombineMeshes != 0u);
    desc.meshSettings.preserveNodeInstancing = (meshPreserveNodeInstancing != 0u);

    // ── Variable-length: dependencies ─────────────────────────────────────
    desc.dependencyCount = depCount;
    for (u32 i = 0u; i < depCount; ++i)
    {
        ok = ok && ReadField(f, &desc.dependencies[i].high, sizeof(u64));
        ok = ok && ReadField(f, &desc.dependencies[i].low,  sizeof(u64));
    }

    // ── Variable-length: paths ─────────────────────────────────────────────
    if (sourcePathLen > 0u)
    {
        ok = ok && ReadField(f, desc.sourcePath, sourcePathLen);
    }
    desc.sourcePath[sourcePathLen] = '\0';

    if (runtimePathLen > 0u)
    {
        ok = ok && ReadField(f, desc.runtimePath, runtimePathLen);
    }
    desc.runtimePath[runtimePathLen] = '\0';

    if (version >= 5u)
    {
        u32 lodCount = 0u;
        ok = ok && ReadField(f, &lodCount, sizeof(lodCount));
        if (!ok || lodCount > kMaxSerializedMeshLods)
        {
            std::fclose(f);
            return Result<AssetDescriptor, AssetDescriptorError>::Err(
                AssetDescriptorError::CorruptData);
        }

        desc.lods.clear();
        desc.lods.reserve(lodCount);
        for (u32 i = 0u; i < lodCount; ++i)
        {
            MeshLOD lod{};
            ok = ok && ReadField(f, &lod.mesh.high, sizeof(lod.mesh.high));
            ok = ok && ReadField(f, &lod.mesh.low, sizeof(lod.mesh.low));
            ok = ok && ReadField(f, &lod.vertexCount, sizeof(lod.vertexCount));
            ok = ok && ReadField(f, &lod.indexCount, sizeof(lod.indexCount));
            ok = ok && ReadField(f, &lod.distance, sizeof(lod.distance));
            ok = ok && ReadField(f, &lod.screenSize, sizeof(lod.screenSize));
            desc.lods.push_back(lod);
        }
    }

    EnsureLoadedMeshLods(desc);

    std::fclose(f);

    if (!ok)
    {
        GEN_LOG_WARN(kLogCategory, "[AssetDescriptor] LoadDescriptor: truncated data in '%s'",
                     pathBuf);
        return Result<AssetDescriptor, AssetDescriptorError>::Err(
            AssetDescriptorError::CorruptData);
    }

    return Result<AssetDescriptor, AssetDescriptorError>::Ok(desc);
}

} // namespace Genesis::Asset
