/// @file MaterialFile.cpp
/// @brief Implementation of .gmat resolution and read/write helpers.

#include <Genesis/Editor/MaterialFile.h>

#include <Genesis/Asset/AssetDatabase.h>
#include <Genesis/Asset/AssetDescriptor.h>

#include <cstdio>
#include <cstring>

namespace Genesis::Editor
{

namespace
{
static constexpr const char* kGmatHeader = "GENESIS_GMAT 1";

[[nodiscard]] bool ParseU32(const char* value, u32& out)
{
    unsigned int temp = 0;
    if (std::sscanf(value, "%u", &temp) != 1)
    {
        return false;
    }
    out = static_cast<u32>(temp);
    return true;
}

[[nodiscard]] bool ParseF32(const char* value, f32& out)
{
    float temp = 0.0f;
    if (std::sscanf(value, "%f", &temp) != 1)
    {
        return false;
    }
    out = temp;
    return true;
}

[[nodiscard]] bool NormalizeToRelativeProjectPath(const char* absolutePath,
                                                  const char* projectRoot,
                                                  char* outRelPath,
                                                  usize outRelPathSize)
{
    if (absolutePath == nullptr || projectRoot == nullptr || outRelPath == nullptr || outRelPathSize == 0)
    {
        return false;
    }

    outRelPath[0] = '\0';

    char absNorm[1024] = {};
    std::snprintf(absNorm, sizeof(absNorm), "%s", absolutePath);
    for (char* p = absNorm; *p != '\0'; ++p)
    {
        if (*p == '\\') { *p = '/'; }
    }

    char rootNorm[1024] = {};
    std::snprintf(rootNorm, sizeof(rootNorm), "%s", projectRoot);
    for (char* p = rootNorm; *p != '\0'; ++p)
    {
        if (*p == '\\') { *p = '/'; }
    }

    const usize rootLen = std::strlen(rootNorm);
    if (rootLen == 0 || std::strncmp(absNorm, rootNorm, rootLen) != 0)
    {
        return false;
    }

    const char* rel = absNorm + rootLen;
    if (*rel == '/') { ++rel; }
    if (*rel == '\0')
    {
        return false;
    }

    const usize relLen = std::strlen(rel);
    if (relLen + 1u > outRelPathSize)
    {
        return false;
    }

    std::memcpy(outRelPath, rel, relLen + 1u);
    return true;
}

[[nodiscard]] bool ResolveTexturePathToAssetId(const char* gmatAbsolutePath,
                                               const char* textureValue,
                                               const Asset::AssetDatabase* assetDatabase,
                                               const char* projectRoot,
                                               Asset::AssetID& outAssetId)
{
    if (gmatAbsolutePath == nullptr || textureValue == nullptr || textureValue[0] == '\0'
        || assetDatabase == nullptr || projectRoot == nullptr || projectRoot[0] == '\0')
    {
        return false;
    }

    char candidateAbs[1024] = {};
    if (((textureValue[0] >= 'A' && textureValue[0] <= 'Z') || (textureValue[0] >= 'a' && textureValue[0] <= 'z'))
        && textureValue[1] == ':')
    {
        std::snprintf(candidateAbs, sizeof(candidateAbs), "%s", textureValue);
    }
    else if (textureValue[0] == '/' || textureValue[0] == '\\')
    {
        std::snprintf(candidateAbs, sizeof(candidateAbs), "%s", textureValue);
    }
    else
    {
        const char* lastSlash = std::strrchr(gmatAbsolutePath, '/');
        const char* lastBackslash = std::strrchr(gmatAbsolutePath, '\\');
        const char* sep = lastSlash;
        if (sep == nullptr || (lastBackslash != nullptr && lastBackslash > sep))
        {
            sep = lastBackslash;
        }

        char folder[1024] = {};
        if (sep != nullptr)
        {
            const usize len = static_cast<usize>(sep - gmatAbsolutePath);
            if (len >= sizeof(folder))
            {
                return false;
            }
            std::memcpy(folder, gmatAbsolutePath, len);
            folder[len] = '\0';
            std::snprintf(candidateAbs, sizeof(candidateAbs), "%s/%s", folder, textureValue);
        }
        else
        {
            std::snprintf(candidateAbs, sizeof(candidateAbs), "%s/%s", projectRoot, textureValue);
        }
    }

    char relPath[1024] = {};
    if (!NormalizeToRelativeProjectPath(candidateAbs, projectRoot, relPath, sizeof(relPath)))
    {
        return false;
    }

    const Asset::AssetDescriptor* desc =
        assetDatabase->FindBySourcePath(StringView(relPath, std::strlen(relPath)));
    if (desc == nullptr)
    {
        return false;
    }

    outAssetId = desc->assetId;
    return true;
}

} // anonymous namespace

bool ResolveMaterialSourcePath(const Asset::AssetDatabase* assetDatabase,
                               const char* projectRoot,
                               Asset::AssetID materialAssetId,
                               char* outPath,
                               usize outPathSize)
{
    if (assetDatabase == nullptr || projectRoot == nullptr || outPath == nullptr || outPathSize == 0)
    {
        return false;
    }

    outPath[0] = '\0';
    if (!materialAssetId.IsValid())
    {
        return false;
    }

    const Asset::AssetDescriptor* descriptor = assetDatabase->FindByID(materialAssetId);
    if (descriptor == nullptr || descriptor->sourcePath[0] == '\0')
    {
        return false;
    }

    std::snprintf(outPath, outPathSize, "%s/%s", projectRoot, descriptor->sourcePath);
    return true;
}

bool LoadMaterialFromGmat(const char* absolutePath,
                          Scene::MaterialComponent& outMaterial)
{
    if (absolutePath == nullptr || absolutePath[0] == '\0')
    {
        return false;
    }

    std::FILE* file = nullptr;
    fopen_s(&file, absolutePath, "rb");
    if (file == nullptr)
    {
        return false;
    }

    char line[256] = {};
    if (std::fgets(line, sizeof(line), file) == nullptr)
    {
        std::fclose(file);
        return false;
    }

    if (std::strncmp(line, kGmatHeader, std::strlen(kGmatHeader)) != 0)
    {
        std::fclose(file);
        return false;
    }

    // Start from canonical defaults so missing keys in older .gmat files do not
    // inherit stale values from a previously loaded material instance.
    Scene::MaterialComponent parsed{};

    while (std::fgets(line, sizeof(line), file) != nullptr)
    {
        const char* equals = std::strchr(line, '=');
        if (equals == nullptr)
        {
            continue;
        }

        char key[64] = {};
        const usize keyLen = static_cast<usize>(equals - line);
        if (keyLen == 0 || keyLen >= sizeof(key))
        {
            continue;
        }

        std::memcpy(key, line, keyLen);
        key[keyLen] = '\0';

        const char* value = equals + 1;
        while (*value == ' ' || *value == '\t')
        {
            ++value;
        }

        if (std::strcmp(key, "materialType") == 0)
        {
            u32 raw = 0;
            if (ParseU32(value, raw))
            {
                parsed.materialType = static_cast<Scene::MaterialType>(raw);
            }
        }
        else if (std::strcmp(key, "alphaType") == 0)
        {
            u32 raw = 0;
            if (ParseU32(value, raw))
            {
                parsed.alphaType = static_cast<Scene::AlphaType>(raw);
            }
        }
        else if (std::strcmp(key, "roughness") == 0)
        {
            static_cast<void>(ParseF32(value, parsed.roughness));
        }
        else if (std::strcmp(key, "specular") == 0)
        {
            static_cast<void>(ParseF32(value, parsed.specular));
        }
        else if (std::strcmp(key, "metallic") == 0)
        {
            static_cast<void>(ParseF32(value, parsed.metallic));
        }
        else if (std::strcmp(key, "alphaCutoff") == 0)
        {
            static_cast<void>(ParseF32(value, parsed.alphaCutoff));
        }
        else if (std::strcmp(key, "baseColor") == 0)
        {
            float x = parsed.baseColor.x;
            float y = parsed.baseColor.y;
            float z = parsed.baseColor.z;
            float w = parsed.baseColor.w;
            if (std::sscanf(value, "%f %f %f %f", &x, &y, &z, &w) == 4)
            {
                parsed.baseColor.x = x;
                parsed.baseColor.y = y;
                parsed.baseColor.z = z;
                parsed.baseColor.w = w;
            }
        }
        else if (std::strcmp(key, "textureIndex") == 0)
        {
            static_cast<void>(ParseU32(value, parsed.textureIndex));
        }
        else if (std::strcmp(key, "albedoTextureAsset") == 0)
        {
            unsigned long long high = 0;
            unsigned long long low = 0;
            if (std::sscanf(value, "%llu %llu", &high, &low) == 2)
            {
                parsed.albedoTextureAssetId = Asset::AssetID{
                    static_cast<u64>(high),
                    static_cast<u64>(low)};
            }
        }
        else if (std::strcmp(key, "normalTextureAsset") == 0)
        {
            unsigned long long high = 0;
            unsigned long long low = 0;
            if (std::sscanf(value, "%llu %llu", &high, &low) == 2)
            {
                parsed.normalTextureAssetId = Asset::AssetID{
                    static_cast<u64>(high),
                    static_cast<u64>(low)};
            }
        }
        else if (std::strcmp(key, "normalMapIntensity") == 0)
        {
            static_cast<void>(ParseF32(value, parsed.normalMapIntensity));
        }
        else if (std::strcmp(key, "uvType") == 0)
        {
            u32 raw = 0;
            if (ParseU32(value, raw))
            {
                parsed.uvType = static_cast<Scene::UVType>(raw);
            }
        }
        else if (std::strcmp(key, "uvTiling") == 0)
        {
            float x = parsed.uvTiling.x;
            float y = parsed.uvTiling.y;
            if (std::sscanf(value, "%f %f", &x, &y) == 2)
            {
                parsed.uvTiling.x = x;
                parsed.uvTiling.y = y;
            }
        }
        else if (std::strcmp(key, "uvOffset") == 0)
        {
            float x = parsed.uvOffset.x;
            float y = parsed.uvOffset.y;
            if (std::sscanf(value, "%f %f", &x, &y) == 2)
            {
                parsed.uvOffset.x = x;
                parsed.uvOffset.y = y;
            }
        }
        else if (std::strcmp(key, "uvScrollSpeed") == 0)
        {
            float x = parsed.uvScrollSpeed.x;
            float y = parsed.uvScrollSpeed.y;
            if (std::sscanf(value, "%f %f", &x, &y) == 2)
            {
                parsed.uvScrollSpeed.x = x;
                parsed.uvScrollSpeed.y = y;
            }
        }
        else if (std::strcmp(key, "uvRotationSpeed") == 0)
        {
            static_cast<void>(ParseF32(value, parsed.uvRotationSpeed));
        }
        else if (std::strcmp(key, "emissiveColor") == 0)
        {
            float x = parsed.emissiveColor.x;
            float y = parsed.emissiveColor.y;
            float z = parsed.emissiveColor.z;
            if (std::sscanf(value, "%f %f %f", &x, &y, &z) == 3)
            {
                parsed.emissiveColor.x = x;
                parsed.emissiveColor.y = y;
                parsed.emissiveColor.z = z;
            }
        }
        else if (std::strcmp(key, "emissiveIntensity") == 0)
        {
            static_cast<void>(ParseF32(value, parsed.emissiveIntensity));
        }
        else if (std::strcmp(key, "emissiveTextureAsset") == 0)
        {
            unsigned long long high = 0;
            unsigned long long low = 0;
            if (std::sscanf(value, "%llu %llu", &high, &low) == 2)
            {
                parsed.emissiveTextureAssetId = Asset::AssetID{
                    static_cast<u64>(high),
                    static_cast<u64>(low)};
            }
        }
        else if (std::strcmp(key, "windEnabled") == 0)
        {
            u32 raw = 0;
            if (ParseU32(value, raw))
            {
                parsed.windEnabled = (raw != 0u);
            }
        }
        else if (std::strcmp(key, "windUseVertexMask") == 0)
        {
            u32 raw = 0;
            if (ParseU32(value, raw))
            {
                parsed.windDistributionType = (raw != 0u)
                    ? Scene::WindDistributionType::VertexColor
                    : Scene::WindDistributionType::Gradient;
            }
        }
        else if (std::strcmp(key, "windDistributionType") == 0)
        {
            u32 raw = 0;
            if (ParseU32(value, raw) && raw <= static_cast<u32>(Scene::WindDistributionType::Random))
            {
                parsed.windDistributionType = static_cast<Scene::WindDistributionType>(raw);
            }
        }
        else if (std::strcmp(key, "windAmplitude") == 0)
        {
            static_cast<void>(ParseF32(value, parsed.windAmplitude));
        }
        else if (std::strcmp(key, "windFrequency") == 0)
        {
            static_cast<void>(ParseF32(value, parsed.windFrequency));
        }
        else if (std::strcmp(key, "windStiffness") == 0)
        {
            static_cast<void>(ParseF32(value, parsed.windStiffness));
        }
        else if (std::strcmp(key, "windGustStrength") == 0)
        {
            static_cast<void>(ParseF32(value, parsed.windGustStrength));
        }
    }

    std::fclose(file);
    outMaterial = parsed;
    return true;
}

bool SaveMaterialToGmat(const char* absolutePath,
                        const Scene::MaterialComponent& material)
{
    if (absolutePath == nullptr || absolutePath[0] == '\0')
    {
        return false;
    }

    std::FILE* file = nullptr;
    fopen_s(&file, absolutePath, "wb");
    if (file == nullptr)
    {
        return false;
    }

    std::fprintf(file, "%s\n", kGmatHeader);
    std::fprintf(file, "materialType=%u\n", static_cast<u32>(material.materialType));
    std::fprintf(file, "alphaType=%u\n", static_cast<u32>(material.alphaType));
    std::fprintf(file, "roughness=%.9g\n", material.roughness);
    std::fprintf(file, "specular=%.9g\n", material.specular);
    std::fprintf(file, "metallic=%.9g\n", material.metallic);
    std::fprintf(file, "alphaCutoff=%.9g\n", material.alphaCutoff);
    std::fprintf(file,
                 "baseColor=%.9g %.9g %.9g %.9g\n",
                 material.baseColor.x,
                 material.baseColor.y,
                 material.baseColor.z,
                 material.baseColor.w);
    std::fprintf(file, "textureIndex=%u\n", material.textureIndex);
    std::fprintf(file,
                 "albedoTextureAsset=%llu %llu\n",
                 static_cast<unsigned long long>(material.albedoTextureAssetId.high),
                 static_cast<unsigned long long>(material.albedoTextureAssetId.low));
    std::fprintf(file,
                 "normalTextureAsset=%llu %llu\n",
                 static_cast<unsigned long long>(material.normalTextureAssetId.high),
                 static_cast<unsigned long long>(material.normalTextureAssetId.low));
    std::fprintf(file, "normalMapIntensity=%.9g\n", material.normalMapIntensity);
    std::fprintf(file, "uvType=%u\n", static_cast<u32>(material.uvType));
    std::fprintf(file, "uvTiling=%.9g %.9g\n", material.uvTiling.x, material.uvTiling.y);
    std::fprintf(file, "uvOffset=%.9g %.9g\n", material.uvOffset.x, material.uvOffset.y);
    std::fprintf(file, "uvScrollSpeed=%.9g %.9g\n", material.uvScrollSpeed.x, material.uvScrollSpeed.y);
    std::fprintf(file, "uvRotationSpeed=%.9g\n", material.uvRotationSpeed);
    std::fprintf(file,
                 "emissiveColor=%.9g %.9g %.9g\n",
                 material.emissiveColor.x,
                 material.emissiveColor.y,
                 material.emissiveColor.z);
    std::fprintf(file, "emissiveIntensity=%.9g\n", material.emissiveIntensity);
    std::fprintf(file,
                 "emissiveTextureAsset=%llu %llu\n",
                 static_cast<unsigned long long>(material.emissiveTextureAssetId.high),
                 static_cast<unsigned long long>(material.emissiveTextureAssetId.low));
    std::fprintf(file, "windEnabled=%u\n", material.windEnabled ? 1u : 0u);
    std::fprintf(
        file,
        "windUseVertexMask=%u\n",
        material.windDistributionType == Scene::WindDistributionType::VertexColor ? 1u : 0u);
    std::fprintf(file,
                 "windDistributionType=%u\n",
                 static_cast<u32>(material.windDistributionType));
    std::fprintf(file, "windAmplitude=%.9g\n", material.windAmplitude);
    std::fprintf(file, "windFrequency=%.9g\n", material.windFrequency);
    std::fprintf(file, "windStiffness=%.9g\n", material.windStiffness);
    std::fprintf(file, "windGustStrength=%.9g\n", material.windGustStrength);

    const int closeResult = std::fclose(file);
    return closeResult == 0;
}

bool ResolveMaterialTextureAssetsFromGmat(const char* absolutePath,
                                          const Asset::AssetDatabase* assetDatabase,
                                          const char* projectRoot,
                                          Scene::MaterialComponent& ioMaterial)
{
    if (absolutePath == nullptr || absolutePath[0] == '\0'
        || assetDatabase == nullptr || projectRoot == nullptr || projectRoot[0] == '\0')
    {
        return false;
    }

    std::FILE* file = nullptr;
    fopen_s(&file, absolutePath, "rb");
    if (file == nullptr)
    {
        return false;
    }

    char line[512] = {};
    if (std::fgets(line, sizeof(line), file) == nullptr)
    {
        std::fclose(file);
        return false;
    }

    if (std::strncmp(line, kGmatHeader, std::strlen(kGmatHeader)) != 0)
    {
        std::fclose(file);
        return false;
    }

    char albedoPath[512] = {};
    char normalPath[512] = {};

    while (std::fgets(line, sizeof(line), file) != nullptr)
    {
        const char* equals = std::strchr(line, '=');
        if (equals == nullptr)
        {
            continue;
        }

        char key[64] = {};
        const usize keyLen = static_cast<usize>(equals - line);
        if (keyLen == 0 || keyLen >= sizeof(key))
        {
            continue;
        }
        std::memcpy(key, line, keyLen);
        key[keyLen] = '\0';

        const char* value = equals + 1;
        while (*value == ' ' || *value == '\t') { ++value; }

        char trimmed[512] = {};
        std::snprintf(trimmed, sizeof(trimmed), "%s", value);
        for (char* p = trimmed; *p != '\0'; ++p)
        {
            if (*p == '\r' || *p == '\n')
            {
                *p = '\0';
                break;
            }
        }

        if (std::strcmp(key, "albedoTexture") == 0)
        {
            std::snprintf(albedoPath, sizeof(albedoPath), "%s", trimmed);
        }
        else if (std::strcmp(key, "normalTexture") == 0)
        {
            std::snprintf(normalPath, sizeof(normalPath), "%s", trimmed);
        }
    }

    std::fclose(file);

    bool changed = false;
    Asset::AssetID resolved{};
    if (albedoPath[0] != '\0' &&
        ResolveTexturePathToAssetId(absolutePath, albedoPath, assetDatabase, projectRoot, resolved))
    {
        ioMaterial.albedoTextureAssetId = resolved;
        changed = true;
    }

    if (normalPath[0] != '\0' &&
        ResolveTexturePathToAssetId(absolutePath, normalPath, assetDatabase, projectRoot, resolved))
    {
        ioMaterial.normalTextureAssetId = resolved;
        changed = true;
    }

    return changed;
}

} // namespace Genesis::Editor
