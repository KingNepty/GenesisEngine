#include <Genesis/Asset/GenaFormat.h>

#include <assimp/Importer.hpp>
#include <assimp/material.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#include <cstdint>
#include <cstring>
#include <cctype>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <string>
#include <vector>

namespace
{

using namespace Genesis::Asset;

struct MeshVertex
{
    float px;
    float py;
    float pz;
    float nx;
    float ny;
    float nz;
    float u;
    float v;
};

struct ImportedSubMesh
{
    std::uint32_t indexOffset = 0;
    std::uint32_t indexCount = 0;
    std::uint32_t materialIndex = 0;
    float boundsMinX = std::numeric_limits<float>::max();
    float boundsMinY = std::numeric_limits<float>::max();
    float boundsMinZ = std::numeric_limits<float>::max();
    float boundsMaxX = std::numeric_limits<float>::lowest();
    float boundsMaxY = std::numeric_limits<float>::lowest();
    float boundsMaxZ = std::numeric_limits<float>::lowest();
    char name[64] = {};
};

enum class ResolvedTextureKind : std::uint8_t
{
    None = 0,
    ExternalFile,
    Embedded,
};

struct ResolvedTextureRef
{
    ResolvedTextureKind kind = ResolvedTextureKind::None;
    std::filesystem::path filePath{};
    unsigned int embeddedIndex = 0;
    std::string rawReference;
};

[[nodiscard]] bool TryResolveExistingTexturePath(
    const std::filesystem::path& inputPath,
    const std::string& rawTexPath,
    std::filesystem::path& outPath)
{
    if (rawTexPath.empty())
    {
        return false;
    }

    std::error_code ec;
    auto existsPath = [&](const std::filesystem::path& path) -> bool
    {
        if (path.empty())
        {
            return false;
        }

        ec.clear();
        if (std::filesystem::exists(path, ec) && !ec)
        {
            outPath = std::filesystem::weakly_canonical(path, ec);
            if (ec)
            {
                outPath = path;
            }
            return true;
        }
        return false;
    };

    std::filesystem::path candidate(rawTexPath);
    if (existsPath(candidate))
    {
        return true;
    }

    if (!candidate.is_absolute())
    {
        if (existsPath(inputPath.parent_path() / candidate))
        {
            return true;
        }
    }

    // DCC tools often bake absolute texture paths from another machine.
    // Fallback by file name near the source mesh when that path is stale.
    const std::filesystem::path fileName = candidate.filename();
    if (fileName.empty())
    {
        return false;
    }

    const std::filesystem::path meshDir = inputPath.parent_path();
    if (existsPath(meshDir / fileName))
    {
        return true;
    }

    static constexpr const char* kCommonTextureDirs[] =
    {
        "textures",
        "Textures",
        "texture",
        "Texture",
        "maps",
        "Maps",
        "materials",
        "Materials",
    };
    for (const char* subdir : kCommonTextureDirs)
    {
        if (existsPath(meshDir / subdir / fileName))
        {
            return true;
        }
    }

    ec.clear();
    for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator(meshDir, ec))
    {
        if (ec)
        {
            break;
        }
        if (!entry.is_regular_file())
        {
            continue;
        }
        if (entry.path().filename() == fileName)
        {
            outPath = entry.path();
            return true;
        }
    }

    return false;
}

[[nodiscard]] bool IsMirroredTransform(const aiMatrix4x4& transform)
{
    // Compute determinant of upper-left 3x3 to detect handedness flips.
    const float a00 = transform.a1;
    const float a01 = transform.a2;
    const float a02 = transform.a3;
    const float a10 = transform.b1;
    const float a11 = transform.b2;
    const float a12 = transform.b3;
    const float a20 = transform.c1;
    const float a21 = transform.c2;
    const float a22 = transform.c3;

    const float det =
        a00 * (a11 * a22 - a12 * a21)
        - a01 * (a10 * a22 - a12 * a20)
        + a02 * (a10 * a21 - a11 * a20);

    return det < 0.0f;
}

[[nodiscard]] bool ImportTexture(
    const std::filesystem::path& inputPath,
    const std::filesystem::path& outputPath);

[[nodiscard]] bool ImportEmbeddedTexture(
    const aiScene* scene,
    unsigned int embeddedIndex,
    const std::filesystem::path& outputPath);

[[nodiscard]] bool ImportEmbeddedTextureAsImage(
    const aiScene* scene,
    unsigned int embeddedIndex,
    const std::filesystem::path& outputPath);

[[nodiscard]] bool WriteGenaFile(
    const std::filesystem::path& outputPath,
    GenaAssetType type,
    const void* typeMetadata,
    std::size_t typeMetadataSize,
    const std::vector<std::uint8_t>& payload);

void AppendNodeMeshes(
    const aiScene* scene,
    const aiNode* node,
    const aiMatrix4x4& parentTransform,
    bool flipUvV,
    std::vector<MeshVertex>& outVertices,
    std::vector<std::uint32_t>& outIndices,
    std::vector<ImportedSubMesh>* outSubMeshes,
    std::unordered_set<unsigned int>* outMaterialSlots)
{
    if (!scene || !node)
    {
        return;
    }

    const aiMatrix4x4 worldTransform = parentTransform * node->mTransformation;
    aiMatrix3x3 normalTransform(worldTransform);
    normalTransform.Inverse();
    normalTransform.Transpose();
    const bool flipWinding = IsMirroredTransform(worldTransform);

    for (unsigned int meshRefIndex = 0; meshRefIndex < node->mNumMeshes; ++meshRefIndex)
    {
        const unsigned int meshIndex = node->mMeshes[meshRefIndex];
        if (meshIndex >= scene->mNumMeshes)
        {
            continue;
        }

        const aiMesh* mesh = scene->mMeshes[meshIndex];
        if (!mesh || mesh->mNumVertices == 0)
        {
            continue;
        }

        unsigned int uvChannel = 0;
        bool hasUv = false;
        for (unsigned int channel = 0; channel < AI_MAX_NUMBER_OF_TEXTURECOORDS; ++channel)
        {
            if (mesh->HasTextureCoords(channel))
            {
                uvChannel = channel;
                hasUv = true;
                break;
            }
        }

        if (outMaterialSlots && mesh->mMaterialIndex < scene->mNumMaterials)
        {
            outMaterialSlots->insert(mesh->mMaterialIndex);
        }

        const std::uint32_t baseVertex = static_cast<std::uint32_t>(outVertices.size());
        outVertices.reserve(outVertices.size() + mesh->mNumVertices);

        for (unsigned int vertexIndex = 0; vertexIndex < mesh->mNumVertices; ++vertexIndex)
        {
            MeshVertex vertex{};

            const aiVector3D transformedPosition = worldTransform * mesh->mVertices[vertexIndex];
            vertex.px = transformedPosition.x;
            vertex.py = transformedPosition.y;
            vertex.pz = transformedPosition.z;

            if (mesh->HasNormals())
            {
                aiVector3D transformedNormal = normalTransform * mesh->mNormals[vertexIndex];
                transformedNormal.Normalize();
                vertex.nx = transformedNormal.x;
                vertex.ny = transformedNormal.y;
                vertex.nz = transformedNormal.z;
            }

            if (hasUv)
            {
                vertex.u = mesh->mTextureCoords[uvChannel][vertexIndex].x;
                const float sourceV = mesh->mTextureCoords[uvChannel][vertexIndex].y;
                vertex.v = flipUvV ? (1.0f - sourceV) : sourceV;
            }

            outVertices.push_back(vertex);
        }

        outIndices.reserve(outIndices.size() + (mesh->mNumFaces * 3u));
        const std::uint32_t subMeshIndexOffset = static_cast<std::uint32_t>(outIndices.size());
        ImportedSubMesh subMesh{};
        subMesh.indexOffset = subMeshIndexOffset;
        subMesh.materialIndex = mesh->mMaterialIndex;

        const char* authoredName = nullptr;
        if (mesh->mName.length > 0 && mesh->mName.C_Str()[0] != '\0')
        {
            authoredName = mesh->mName.C_Str();
        }
        else if (node->mName.length > 0 && node->mName.C_Str()[0] != '\0')
        {
            authoredName = node->mName.C_Str();
        }
        else
        {
            authoredName = "SubMesh";
        }

        const std::size_t authoredNameLen = std::strlen(authoredName);
        const std::size_t copyLen = std::min(authoredNameLen, sizeof(subMesh.name) - 1);
        std::memcpy(subMesh.name, authoredName, copyLen);
        subMesh.name[copyLen] = '\0';

        const auto expandBounds = [&subMesh](const MeshVertex& vertex)
        {
            subMesh.boundsMinX = std::min(subMesh.boundsMinX, vertex.px);
            subMesh.boundsMinY = std::min(subMesh.boundsMinY, vertex.py);
            subMesh.boundsMinZ = std::min(subMesh.boundsMinZ, vertex.pz);
            subMesh.boundsMaxX = std::max(subMesh.boundsMaxX, vertex.px);
            subMesh.boundsMaxY = std::max(subMesh.boundsMaxY, vertex.py);
            subMesh.boundsMaxZ = std::max(subMesh.boundsMaxZ, vertex.pz);
        };

        for (unsigned int faceIndex = 0; faceIndex < mesh->mNumFaces; ++faceIndex)
        {
            const aiFace& face = mesh->mFaces[faceIndex];
            if (face.mNumIndices != 3)
            {
                continue;
            }

            if (face.mIndices[0] >= mesh->mNumVertices
                || face.mIndices[1] >= mesh->mNumVertices
                || face.mIndices[2] >= mesh->mNumVertices)
            {
                continue;
            }

            const std::uint32_t i0 = baseVertex + static_cast<std::uint32_t>(face.mIndices[0]);
            const std::uint32_t i1 = baseVertex + static_cast<std::uint32_t>(face.mIndices[1]);
            const std::uint32_t i2 = baseVertex + static_cast<std::uint32_t>(face.mIndices[2]);

            if (flipWinding)
            {
                outIndices.push_back(i0);
                outIndices.push_back(i2);
                outIndices.push_back(i1);
            }
            else
            {
                outIndices.push_back(i0);
                outIndices.push_back(i1);
                outIndices.push_back(i2);
            }

            expandBounds(outVertices[i0]);
            expandBounds(outVertices[i1]);
            expandBounds(outVertices[i2]);
        }

        subMesh.indexCount = static_cast<std::uint32_t>(outIndices.size()) - subMeshIndexOffset;
        if (outSubMeshes && subMesh.indexCount > 0)
        {
            outSubMeshes->push_back(subMesh);
        }
    }

    for (unsigned int childIndex = 0; childIndex < node->mNumChildren; ++childIndex)
    {
        AppendNodeMeshes(
            scene,
            node->mChildren[childIndex],
            worldTransform,
            flipUvV,
            outVertices,
            outIndices,
            outSubMeshes,
            outMaterialSlots);
    }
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
        return "slot";
    }
    return sanitized;
}

[[nodiscard]] bool TryResolveMaterialTexturePath(
    const aiScene* scene,
    const std::filesystem::path& inputPath,
    const aiMaterial* material,
    ResolvedTextureRef& outTextureRef)
{
    if (!scene || !material)
    {
        return false;
    }

    aiString texturePath;
    bool hasTexture = false;

#ifdef AI_MATKEY_BASE_COLOR_TEXTURE
    if (material->GetTextureCount(aiTextureType_BASE_COLOR) > 0
        && material->GetTexture(aiTextureType_BASE_COLOR, 0, &texturePath) == AI_SUCCESS)
    {
        hasTexture = true;
    }
#endif

    if (!hasTexture
        && material->GetTextureCount(aiTextureType_DIFFUSE) > 0
        && material->GetTexture(aiTextureType_DIFFUSE, 0, &texturePath) == AI_SUCCESS)
    {
        hasTexture = true;
    }

    if (!hasTexture)
    {
        return false;
    }

    const std::string rawTexPath(texturePath.C_Str());
    if (rawTexPath.empty())
    {
        return false;
    }

    outTextureRef = ResolvedTextureRef{};
    outTextureRef.rawReference = rawTexPath;

    if (rawTexPath[0] == '*')
    {
        if (rawTexPath.size() < 2)
        {
            return false;
        }

        unsigned int embeddedIndex = 0;
        for (std::size_t i = 1; i < rawTexPath.size(); ++i)
        {
            const char c = rawTexPath[i];
            if (c < '0' || c > '9')
            {
                return false;
            }
            embeddedIndex = embeddedIndex * 10u + static_cast<unsigned int>(c - '0');
        }

        if (embeddedIndex >= scene->mNumTextures)
        {
            return false;
        }

        outTextureRef.kind = ResolvedTextureKind::Embedded;
        outTextureRef.embeddedIndex = embeddedIndex;
        return true;
    }

    std::filesystem::path resolvedPath;
    if (!TryResolveExistingTexturePath(inputPath, rawTexPath, resolvedPath))
    {
        return false;
    }

    outTextureRef.kind = ResolvedTextureKind::ExternalFile;
    outTextureRef.filePath = resolvedPath;
    return true;
}

[[nodiscard]] bool TryResolveMaterialNormalTexturePath(
    const aiScene* scene,
    const std::filesystem::path& inputPath,
    const aiMaterial* material,
    ResolvedTextureRef& outTextureRef)
{
    if (!scene || !material)
    {
        return false;
    }

    aiString texturePath;
    bool hasTexture = false;

    if (material->GetTextureCount(aiTextureType_NORMALS) > 0
        && material->GetTexture(aiTextureType_NORMALS, 0, &texturePath) == AI_SUCCESS)
    {
        hasTexture = true;
    }

    if (!hasTexture
        && material->GetTextureCount(aiTextureType_HEIGHT) > 0
        && material->GetTexture(aiTextureType_HEIGHT, 0, &texturePath) == AI_SUCCESS)
    {
        hasTexture = true;
    }

    if (!hasTexture)
    {
        return false;
    }

    const std::string rawTexPath(texturePath.C_Str());
    if (rawTexPath.empty())
    {
        return false;
    }

    outTextureRef = ResolvedTextureRef{};
    outTextureRef.rawReference = rawTexPath;

    if (rawTexPath[0] == '*')
    {
        if (rawTexPath.size() < 2)
        {
            return false;
        }

        unsigned int embeddedIndex = 0;
        for (std::size_t i = 1; i < rawTexPath.size(); ++i)
        {
            const char c = rawTexPath[i];
            if (c < '0' || c > '9')
            {
                return false;
            }
            embeddedIndex = embeddedIndex * 10u + static_cast<unsigned int>(c - '0');
        }

        if (embeddedIndex >= scene->mNumTextures)
        {
            return false;
        }

        outTextureRef.kind = ResolvedTextureKind::Embedded;
        outTextureRef.embeddedIndex = embeddedIndex;
        return true;
    }

    std::filesystem::path resolvedPath;
    if (!TryResolveExistingTexturePath(inputPath, rawTexPath, resolvedPath))
    {
        return false;
    }

    outTextureRef.kind = ResolvedTextureKind::ExternalFile;
    outTextureRef.filePath = resolvedPath;
    return true;
}

[[nodiscard]] bool ImportTextureFromRgbaPixels(
    const std::uint8_t* rgbaPixels,
    int width,
    int height,
    const std::string& sourceLabel,
    const std::filesystem::path& outputPath)
{
    if (!rgbaPixels || width <= 0 || height <= 0)
    {
        return false;
    }

    const std::size_t pixelBytes = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u;
    std::vector<std::uint8_t> payload(pixelBytes);
    std::memcpy(payload.data(), rgbaPixels, pixelBytes);

    GenaTextureMetadata textureMetadata{};
    textureMetadata.width = static_cast<std::uint32_t>(width);
    textureMetadata.height = static_cast<std::uint32_t>(height);
    textureMetadata.mipCount = 1;
    textureMetadata.format = static_cast<std::uint32_t>(GenaTextureFormat::RGBA8Unorm);
    textureMetadata.pixelDataOffset = 0;
    textureMetadata.pixelDataSize = static_cast<std::uint32_t>(pixelBytes);

    if (!WriteGenaFile(outputPath, GenaAssetType::Texture, &textureMetadata, sizeof(textureMetadata), payload))
    {
        return false;
    }

    std::cout << "Imported texture: " << sourceLabel << " -> " << outputPath.string() << "\n";
    std::cout << "  Size: " << width << "x" << height << " RGBA8\n";
    return true;
}

[[nodiscard]] bool ExportTextureFromRgbaPixelsAsPng(
    const std::uint8_t* rgbaPixels,
    int width,
    int height,
    const std::filesystem::path& outputPath,
    const std::string& sourceLabel)
{
    if (!rgbaPixels || width <= 0 || height <= 0)
    {
        return false;
    }

    std::filesystem::create_directories(outputPath.parent_path());
    const std::string outputUtf8 = outputPath.string();
    const int strideBytes = width * 4;
    const int writeOk = stbi_write_png(outputUtf8.c_str(), width, height, 4, rgbaPixels, strideBytes);
    if (writeOk == 0)
    {
        std::cerr << "Failed to write extracted texture image: " << outputPath.string() << "\n";
        return false;
    }

    std::cout << "Extracted texture: " << sourceLabel << " -> " << outputPath.string() << "\n";
    std::cout << "  Size: " << width << "x" << height << " RGBA8\n";
    return true;
}

[[nodiscard]] bool ImportEmbeddedTexture(
    const aiScene* scene,
    unsigned int embeddedIndex,
    const std::filesystem::path& outputPath)
{
    if (!scene || embeddedIndex >= scene->mNumTextures)
    {
        return false;
    }

    const aiTexture* texture = scene->mTextures[embeddedIndex];
    if (!texture)
    {
        return false;
    }

    if (texture->mHeight == 0)
    {
        const int compressedBytes = static_cast<int>(texture->mWidth);
        if (compressedBytes <= 0)
        {
            return false;
        }

        int width = 0;
        int height = 0;
        int channels = 0;
        stbi_uc* pixels = stbi_load_from_memory(
            reinterpret_cast<const stbi_uc*>(texture->pcData),
            compressedBytes,
            &width,
            &height,
            &channels,
            4);
        if (!pixels)
        {
            std::cerr << "Failed to decode embedded compressed texture *" << embeddedIndex << "\n";
            return false;
        }

        const bool ok = ImportTextureFromRgbaPixels(
            pixels,
            width,
            height,
            std::string("embedded*") + std::to_string(embeddedIndex),
            outputPath);
        stbi_image_free(pixels);
        return ok;
    }

    const int width = static_cast<int>(texture->mWidth);
    const int height = static_cast<int>(texture->mHeight);
    if (width <= 0 || height <= 0)
    {
        return false;
    }

    const std::size_t pixelCount = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    std::vector<std::uint8_t> rgba(pixelCount * 4u);
    for (std::size_t i = 0; i < pixelCount; ++i)
    {
        const aiTexel texel = texture->pcData[i];
        rgba[i * 4u + 0u] = texel.r;
        rgba[i * 4u + 1u] = texel.g;
        rgba[i * 4u + 2u] = texel.b;
        rgba[i * 4u + 3u] = texel.a;
    }

    return ImportTextureFromRgbaPixels(
        rgba.data(),
        width,
        height,
        std::string("embedded*") + std::to_string(embeddedIndex),
        outputPath);
}

[[nodiscard]] bool ImportEmbeddedTextureAsImage(
    const aiScene* scene,
    unsigned int embeddedIndex,
    const std::filesystem::path& outputPath)
{
    if (!scene || embeddedIndex >= scene->mNumTextures)
    {
        return false;
    }

    const aiTexture* texture = scene->mTextures[embeddedIndex];
    if (!texture)
    {
        return false;
    }

    if (texture->mHeight == 0)
    {
        const int compressedBytes = static_cast<int>(texture->mWidth);
        if (compressedBytes <= 0)
        {
            return false;
        }

        int width = 0;
        int height = 0;
        int channels = 0;
        stbi_uc* pixels = stbi_load_from_memory(
            reinterpret_cast<const stbi_uc*>(texture->pcData),
            compressedBytes,
            &width,
            &height,
            &channels,
            4);
        if (!pixels)
        {
            std::cerr << "Failed to decode embedded compressed texture *" << embeddedIndex << "\n";
            return false;
        }

        const bool ok = ExportTextureFromRgbaPixelsAsPng(
            pixels,
            width,
            height,
            outputPath,
            std::string("embedded*") + std::to_string(embeddedIndex));
        stbi_image_free(pixels);
        return ok;
    }

    const int width = static_cast<int>(texture->mWidth);
    const int height = static_cast<int>(texture->mHeight);
    if (width <= 0 || height <= 0)
    {
        return false;
    }

    const std::size_t pixelCount = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    std::vector<std::uint8_t> rgba(pixelCount * 4u);
    for (std::size_t i = 0; i < pixelCount; ++i)
    {
        const aiTexel texel = texture->pcData[i];
        rgba[i * 4u + 0u] = texel.r;
        rgba[i * 4u + 1u] = texel.g;
        rgba[i * 4u + 2u] = texel.b;
        rgba[i * 4u + 3u] = texel.a;
    }

    return ExportTextureFromRgbaPixelsAsPng(
        rgba.data(),
        width,
        height,
        outputPath,
        std::string("embedded*") + std::to_string(embeddedIndex));
}

[[nodiscard]] bool ExportExternalTextureAsImage(
    const std::filesystem::path& sourceTexturePath,
    const std::filesystem::path& outputPath)
{
    std::filesystem::create_directories(outputPath.parent_path());
    std::error_code ec;
    std::filesystem::copy_file(
        sourceTexturePath,
        outputPath,
        std::filesystem::copy_options::overwrite_existing,
        ec);
    if (!ec)
    {
        std::cout << "Extracted texture: " << sourceTexturePath.string() << " -> " << outputPath.string() << "\n";
        return true;
    }

    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc* pixels = stbi_load(sourceTexturePath.string().c_str(), &width, &height, &channels, 4);
    if (!pixels)
    {
        return false;
    }

    const bool ok = ExportTextureFromRgbaPixelsAsPng(
        pixels,
        width,
        height,
        outputPath,
        sourceTexturePath.string());
    stbi_image_free(pixels);
    return ok;
}

void WriteMaterialSlotGmat(
    const std::filesystem::path& outputPath,
    const aiMaterial* material,
    const std::string& albedoTextureFileName,
    const std::string& normalTextureFileName)
{
    if (!material)
    {
        return;
    }

    std::filesystem::create_directories(outputPath.parent_path());

    aiColor4D baseColor(1.0f, 1.0f, 1.0f, 1.0f);
#ifdef AI_MATKEY_BASE_COLOR
    if (aiGetMaterialColor(material, AI_MATKEY_BASE_COLOR, &baseColor) != AI_SUCCESS)
#endif
    {
        static_cast<void>(aiGetMaterialColor(material, AI_MATKEY_COLOR_DIFFUSE, &baseColor));
    }

    float roughness = 0.5f;
    float metallic = 0.0f;
    float specular = 0.5f;
    static_cast<void>(aiGetMaterialFloat(material, AI_MATKEY_ROUGHNESS_FACTOR, &roughness));
    static_cast<void>(aiGetMaterialFloat(material, AI_MATKEY_METALLIC_FACTOR, &metallic));
    static_cast<void>(aiGetMaterialFloat(material, AI_MATKEY_SPECULAR_FACTOR, &specular));

    std::ofstream file(outputPath, std::ios::binary);
    if (!file.is_open())
    {
        std::cerr << "Failed to write material slot file: " << outputPath.string() << "\n";
        return;
    }

    file << "GENESIS_GMAT 1\n";
    file << "materialType=0\n";
    file << "alphaType=0\n";
    file << "roughness=" << roughness << "\n";
    file << "specular=" << specular << "\n";
    file << "metallic=" << metallic << "\n";
    file << "alphaCutoff=0.5\n";
    file << "baseColor="
         << baseColor.r << " "
         << baseColor.g << " "
         << baseColor.b << " "
         << baseColor.a << "\n";
    file << "textureIndex=0\n";
    if (!albedoTextureFileName.empty())
    {
        file << "albedoTexture=" << albedoTextureFileName << "\n";
    }
    if (!normalTextureFileName.empty())
    {
        file << "normalTexture=" << normalTextureFileName << "\n";
    }
}

void ImportMaterialSlotsAndTextures(
    const aiScene* scene,
    const std::filesystem::path& inputPath,
    const std::filesystem::path& extractionRoot,
    bool extractTextures,
    bool extractMaterials,
    const std::vector<unsigned int>& compactToSourceMaterialSlots)
{
    if (!scene || compactToSourceMaterialSlots.empty() || (!extractTextures && !extractMaterials))
    {
        return;
    }

    const std::filesystem::path outputDir = extractionRoot;
    std::filesystem::create_directories(outputDir);
    const std::string meshStem = SanitizeToken(inputPath.stem().string());

    // Clear previous generated slot artifacts for this mesh so slot mapping
    // stays one-to-one across reimports.
    {
        std::error_code ec;
        for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(outputDir, ec))
        {
            if (ec || !entry.is_regular_file())
            {
                continue;
            }

            const std::string fileName = entry.path().filename().string();
            const std::string prefix = meshStem + "_mat";
            if (fileName.rfind(prefix, 0) != 0)
            {
                continue;
            }

            std::filesystem::remove(entry.path(), ec);
            ec.clear();
        }
    }

    std::unordered_map<std::string, std::string> importedTextureOutputs;

    for (unsigned int compactSlotIndex = 0;
         compactSlotIndex < static_cast<unsigned int>(compactToSourceMaterialSlots.size());
         ++compactSlotIndex)
    {
        const unsigned int sourceSlotIndex = compactToSourceMaterialSlots[compactSlotIndex];
        if (sourceSlotIndex >= scene->mNumMaterials)
        {
            continue;
        }

        const aiMaterial* material = scene->mMaterials[sourceSlotIndex];
        if (!material)
        {
            continue;
        }

        aiString materialName;
        const bool hasName = material->Get(AI_MATKEY_NAME, materialName) == AI_SUCCESS;
        const std::string slotName = hasName ? materialName.C_Str() : ("slot" + std::to_string(compactSlotIndex));
        const std::string sanitizedSlotName = SanitizeToken(slotName);

        std::string albedoTextureFileName;
        std::string normalTextureFileName;

        const auto importTextureForSlot = [&](const ResolvedTextureRef& textureRef,
                                              const char* mapSuffix,
                                              std::string& outTextureFileName)
        {
            std::string sourceTextureKey;
            std::string texStem;
            bool importOk = false;
            std::string importErrorLabel;

            if (textureRef.kind == ResolvedTextureKind::ExternalFile)
            {
                sourceTextureKey = std::string("file:") + textureRef.filePath.generic_string();
                texStem = SanitizeToken(textureRef.filePath.stem().string());
                importErrorLabel = textureRef.filePath.string();
            }
            else if (textureRef.kind == ResolvedTextureKind::Embedded)
            {
                sourceTextureKey = std::string("embedded:") + std::to_string(textureRef.embeddedIndex);
                texStem = std::string("embedded") + std::to_string(textureRef.embeddedIndex);
                importErrorLabel = std::string("embedded*") + std::to_string(textureRef.embeddedIndex);
            }
            else
            {
                sourceTextureKey.clear();
            }

            if (sourceTextureKey.empty())
            {
                return;
            }

            sourceTextureKey += std::string("|") + mapSuffix;

            auto importedIt = importedTextureOutputs.find(sourceTextureKey);
            if (importedIt != importedTextureOutputs.end())
            {
                outTextureFileName = importedIt->second;
            }
            else if (extractTextures)
            {
                const std::string textureOutputFileName =
                    [&]() -> std::string
                    {
                        std::string ext = ".png";
                        if (textureRef.kind == ResolvedTextureKind::ExternalFile)
                        {
                            ext = textureRef.filePath.extension().string();
                            if (ext.empty())
                            {
                                ext = ".png";
                            }
                        }
                        return meshStem + "_mat" + std::to_string(compactSlotIndex) + "_" + texStem + "_" + mapSuffix + ext;
                    }();
                const std::filesystem::path textureOutputPath = outputDir / textureOutputFileName;
                const std::filesystem::path legacyGenaPath =
                    outputDir / (meshStem + "_mat" + std::to_string(compactSlotIndex) + "_" + texStem + "_" + mapSuffix + ".gena");
                const std::filesystem::path legacyGenaSidecar =
                    outputDir / (meshStem + "_mat" + std::to_string(compactSlotIndex) + "_" + texStem + "_" + mapSuffix + ".gena.genasset");

                std::error_code removeEc;
                std::filesystem::remove(legacyGenaPath, removeEc);
                removeEc.clear();
                std::filesystem::remove(legacyGenaSidecar, removeEc);

                if (textureRef.kind == ResolvedTextureKind::ExternalFile)
                {
                    importOk = ExportExternalTextureAsImage(textureRef.filePath, textureOutputPath);
                }
                else if (textureRef.kind == ResolvedTextureKind::Embedded)
                {
                    importOk = ImportEmbeddedTextureAsImage(scene, textureRef.embeddedIndex, textureOutputPath);
                }

                if (importOk)
                {
                    outTextureFileName = textureOutputFileName;
                    importedTextureOutputs.emplace(sourceTextureKey, textureOutputFileName);
                }
                else
                {
                    std::cerr << "Warning: failed to auto-import texture for material slot "
                              << compactSlotIndex << " (" << mapSuffix << ") from " << importErrorLabel << "\n";
                }
            }
        };

        ResolvedTextureRef albedoRef{};
        if (TryResolveMaterialTexturePath(scene, inputPath, material, albedoRef))
        {
            importTextureForSlot(albedoRef, "albedo", albedoTextureFileName);
        }
        else if (material->GetTextureCount(aiTextureType_DIFFUSE) > 0
#ifdef AI_MATKEY_BASE_COLOR_TEXTURE
                 || material->GetTextureCount(aiTextureType_BASE_COLOR) > 0
#endif
        )
        {
            std::cerr << "Warning: failed to resolve albedo texture for material slot "
                  << compactSlotIndex << " (" << sanitizedSlotName << ")\n";
        }

        ResolvedTextureRef normalRef{};
        if (TryResolveMaterialNormalTexturePath(scene, inputPath, material, normalRef))
        {
            importTextureForSlot(normalRef, "normal", normalTextureFileName);
        }
        else if (material->GetTextureCount(aiTextureType_NORMALS) > 0
                 || material->GetTextureCount(aiTextureType_HEIGHT) > 0)
        {
            std::cerr << "Warning: failed to resolve normal texture for material slot "
                      << compactSlotIndex << " (" << sanitizedSlotName << ")\n";
        }

        if (extractMaterials)
        {
            const std::filesystem::path gmatPath =
                outputDir / (meshStem + "_mat" + std::to_string(compactSlotIndex) + "_" + sanitizedSlotName + ".gmat");
            WriteMaterialSlotGmat(gmatPath, material, albedoTextureFileName, normalTextureFileName);
            std::cout << "Imported material slot: " << compactSlotIndex
                      << " (source " << sourceSlotIndex << ") -> " << gmatPath.string() << "\n";
        }
    }
}

[[nodiscard]] bool WriteGenaFile(
    const std::filesystem::path& outputPath,
    GenaAssetType type,
    const void* typeMetadata,
    std::size_t typeMetadataSize,
    const std::vector<std::uint8_t>& payload)
{
    std::filesystem::create_directories(outputPath.parent_path());

    std::ofstream file(outputPath, std::ios::binary);
    if (!file.is_open())
    {
        std::cerr << "Failed to open output path: " << outputPath.string() << "\n";
        return false;
    }

    GenaHeader header{};
    header.magic[0] = kGenaMagic[0];
    header.magic[1] = kGenaMagic[1];
    header.magic[2] = kGenaMagic[2];
    header.magic[3] = kGenaMagic[3];
    header.version = kGenaVersion;
    header.type = static_cast<std::uint32_t>(type);
    header.dataSize = static_cast<std::uint32_t>(payload.size());

    GenaMetadataHeader metadata{};
    metadata.dependencyCount = 0;
    metadata.typeMetadataSize = static_cast<std::uint32_t>(typeMetadataSize);

    file.write(reinterpret_cast<const char*>(&header), sizeof(header));
    file.write(reinterpret_cast<const char*>(&metadata), sizeof(metadata));

    if (typeMetadata && typeMetadataSize > 0)
    {
        file.write(reinterpret_cast<const char*>(typeMetadata), static_cast<std::streamsize>(typeMetadataSize));
    }

    if (!payload.empty())
    {
        file.write(reinterpret_cast<const char*>(payload.data()), static_cast<std::streamsize>(payload.size()));
    }

    if (!file.good())
    {
        std::cerr << "Failed writing .gena file: " << outputPath.string() << "\n";
        return false;
    }

    return true;
}

[[nodiscard]] bool ImportTexture(
    const std::filesystem::path& inputPath,
    const std::filesystem::path& outputPath)
{
    int width = 0;
    int height = 0;
    int channels = 0;

    stbi_uc* pixels = stbi_load(inputPath.string().c_str(), &width, &height, &channels, 4);
    if (!pixels)
    {
        std::cerr << "Texture load failed: " << inputPath.string() << "\n";
        return false;
    }

    const bool ok = ImportTextureFromRgbaPixels(
        pixels,
        width,
        height,
        inputPath.string(),
        outputPath);
    stbi_image_free(pixels);
    return ok;
}

[[nodiscard]] bool ImportMesh(
    const std::filesystem::path& inputPath,
    const std::filesystem::path& outputPath,
    bool extractTextures,
    bool extractMaterials)
{
    // Material auto-setup relies on extracted texture files.
    if (extractMaterials)
    {
        extractTextures = true;
    }

    std::string meshExt = inputPath.extension().string();
    for (char& c : meshExt)
    {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }

    // Most imported formats here (FBX/OBJ/DAE/GLTF/GLB) need V remap for our runtime convention.
    // Flip V on import so runtime shader sampling remains consistent across formats.
    const bool flipUvV =
        (meshExt == ".fbx" || meshExt == ".obj" || meshExt == ".dae" || meshExt == ".gltf" || meshExt == ".glb");

    unsigned int postProcessFlags = aiProcess_Triangulate
        | aiProcess_JoinIdenticalVertices
        | aiProcess_GenSmoothNormals
        | aiProcess_CalcTangentSpace
        | aiProcess_ImproveCacheLocality;

    Assimp::Importer importer;

    const aiScene* scene = importer.ReadFile(
        inputPath.string().c_str(),
        postProcessFlags);

    if (!scene || !scene->HasMeshes() || scene->mNumMeshes == 0)
    {
        std::cerr << "Mesh import failed: " << inputPath.string() << "\n";
        std::cerr << "Assimp error: " << importer.GetErrorString() << "\n";
        return false;
    }

    if (!scene->mRootNode)
    {
        std::cerr << "Mesh import failed: invalid scene root node\n";
        return false;
    }

    std::vector<MeshVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<ImportedSubMesh> subMeshes;
    std::unordered_set<unsigned int> usedMaterialSlots;

    const aiMatrix4x4 identity;
    AppendNodeMeshes(scene, scene->mRootNode, identity, flipUvV, vertices, indices, &subMeshes, &usedMaterialSlots);

    if (vertices.empty() || indices.empty())
    {
        std::cerr << "Mesh import failed: no triangle geometry in scene\n";
        return false;
    }

    std::vector<unsigned int> sourceMaterialSlots;
    sourceMaterialSlots.reserve(usedMaterialSlots.size());
    for (unsigned int sourceSlot : usedMaterialSlots)
    {
        sourceMaterialSlots.push_back(sourceSlot);
    }
    std::sort(sourceMaterialSlots.begin(), sourceMaterialSlots.end());

    std::unordered_map<unsigned int, unsigned int> sourceToCompactMaterialSlot;
    sourceToCompactMaterialSlot.reserve(sourceMaterialSlots.size());
    for (unsigned int compact = 0; compact < static_cast<unsigned int>(sourceMaterialSlots.size()); ++compact)
    {
        sourceToCompactMaterialSlot[sourceMaterialSlots[compact]] = compact;
    }

    for (ImportedSubMesh& subMesh : subMeshes)
    {
        const auto it = sourceToCompactMaterialSlot.find(subMesh.materialIndex);
        if (it != sourceToCompactMaterialSlot.end())
        {
            subMesh.materialIndex = it->second;
        }
        else
        {
            subMesh.materialIndex = 0;
        }
    }

    const std::size_t vertexBytes = vertices.size() * sizeof(MeshVertex);
    const std::size_t indexBytes = indices.size() * sizeof(std::uint32_t);

    const std::size_t subMeshBytes = subMeshes.size() * sizeof(GenaMeshSubMeshNamedEx);
    std::vector<std::uint8_t> payload(vertexBytes + indexBytes + subMeshBytes);
    if (vertexBytes > 0)
    {
        std::memcpy(payload.data(), vertices.data(), vertexBytes);
    }
    if (indexBytes > 0)
    {
        std::memcpy(payload.data() + vertexBytes, indices.data(), indexBytes);
    }

    const std::size_t subMeshDataOffset = vertexBytes + indexBytes;
    for (std::size_t i = 0; i < subMeshes.size(); ++i)
    {
        GenaMeshSubMeshNamedEx packedSubMesh{};
        packedSubMesh.indexOffset = subMeshes[i].indexOffset;
        packedSubMesh.indexCount = subMeshes[i].indexCount;
        packedSubMesh.materialIndex = subMeshes[i].materialIndex;
        packedSubMesh.reserved0 = 0;
        packedSubMesh.boundsMinX = subMeshes[i].boundsMinX;
        packedSubMesh.boundsMinY = subMeshes[i].boundsMinY;
        packedSubMesh.boundsMinZ = subMeshes[i].boundsMinZ;
        packedSubMesh.boundsMaxX = subMeshes[i].boundsMaxX;
        packedSubMesh.boundsMaxY = subMeshes[i].boundsMaxY;
        packedSubMesh.boundsMaxZ = subMeshes[i].boundsMaxZ;
        std::memcpy(packedSubMesh.name, subMeshes[i].name, sizeof(packedSubMesh.name));

        std::memcpy(
            payload.data() + subMeshDataOffset + (i * sizeof(GenaMeshSubMeshNamedEx)),
            &packedSubMesh,
            sizeof(GenaMeshSubMeshNamedEx));
    }

    GenaMeshMetadataEx meshMetadata{};
    meshMetadata.base.vertexCount = static_cast<std::uint32_t>(vertices.size());
    meshMetadata.base.indexCount = static_cast<std::uint32_t>(indices.size());
    meshMetadata.base.vertexStride = static_cast<std::uint32_t>(sizeof(MeshVertex));
    meshMetadata.base.indexElementSize = static_cast<std::uint32_t>(sizeof(std::uint32_t));
    meshMetadata.base.vertexDataOffset = 0;
    meshMetadata.base.vertexDataSize = static_cast<std::uint32_t>(vertexBytes);
    meshMetadata.base.indexDataOffset = static_cast<std::uint32_t>(vertexBytes);
    meshMetadata.base.indexDataSize = static_cast<std::uint32_t>(indexBytes);
    meshMetadata.subMeshCount = static_cast<std::uint32_t>(subMeshes.size());
    meshMetadata.subMeshDataOffset = static_cast<std::uint32_t>(subMeshDataOffset);
    meshMetadata.subMeshDataSize = static_cast<std::uint32_t>(subMeshBytes);
    meshMetadata.reserved0 = 0;

    if (!WriteGenaFile(outputPath, GenaAssetType::Mesh, &meshMetadata, sizeof(meshMetadata), payload))
    {
        return false;
    }

    const std::filesystem::path extractionRoot =
        inputPath.parent_path() / (SanitizeToken(inputPath.stem().string()) + "_extracted");
    ImportMaterialSlotsAndTextures(
        scene,
        inputPath,
        extractionRoot,
        extractTextures,
        extractMaterials,
        sourceMaterialSlots);

    std::cout << "Imported mesh: " << inputPath.string() << " -> " << outputPath.string() << "\n";
    std::cout << "  Vertices: " << meshMetadata.base.vertexCount << ", Indices: " << meshMetadata.base.indexCount << "\n";
    std::cout << "  Submeshes: " << meshMetadata.subMeshCount << "\n";
    std::cout << "  Material slots: " << sourceMaterialSlots.size() << "\n";
    std::cout << "  UV V flip: " << (flipUvV ? "enabled" : "disabled") << " (extension: " << meshExt << ")\n";
    return true;
}

[[nodiscard]] bool HasMeshExtension(const std::string& ext)
{
    return ext == ".gltf" || ext == ".glb" || ext == ".fbx" || ext == ".obj" || ext == ".dae";
}

[[nodiscard]] bool HasTextureExtension(const std::string& ext)
{
    return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".tga" || ext == ".bmp";
}

[[nodiscard]] void PrintUsage()
{
    std::cout << "GenesisImporter usage:\n";
    std::cout << "  GenesisImporter --input <file> --output <file.gena> [--type mesh|texture] [--extract-textures] [--extract-materials]\n";
    std::cout << "\n";
    std::cout << "Examples:\n";
    std::cout << "  GenesisImporter --input hero.gltf --output hero_mesh.gena --type mesh\n";
    std::cout << "  GenesisImporter --input albedo.png --output albedo_tex.gena --type texture\n";
}

} // namespace

int main(int argc, char** argv)
{
    std::filesystem::path inputPath;
    std::filesystem::path outputPath;
    std::string typeArg;
    bool extractTextures = true;
    bool extractMaterials = true;

    for (int i = 1; i < argc; ++i)
    {
        const std::string arg = argv[i];

        if ((arg == "--input" || arg == "-i") && (i + 1) < argc)
        {
            inputPath = argv[++i];
        }
        else if ((arg == "--output" || arg == "-o") && (i + 1) < argc)
        {
            outputPath = argv[++i];
        }
        else if ((arg == "--type" || arg == "-t") && (i + 1) < argc)
        {
            typeArg = argv[++i];
        }
        else if (arg == "--help" || arg == "-h")
        {
            PrintUsage();
            return 0;
        }
        else if (arg == "--extract-textures")
        {
            extractTextures = true;
        }
        else if (arg == "--extract-materials")
        {
            extractMaterials = true;
        }
        else
        {
            std::cerr << "Unknown argument: " << arg << "\n";
            PrintUsage();
            return 1;
        }
    }

    if (inputPath.empty() || outputPath.empty())
    {
        PrintUsage();
        return 1;
    }

    if (!std::filesystem::exists(inputPath))
    {
        std::cerr << "Input file does not exist: " << inputPath.string() << "\n";
        return 1;
    }

    if (typeArg.empty())
    {
        std::string ext = inputPath.extension().string();
        for (char& c : ext)
        {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }

        if (HasMeshExtension(ext))
        {
            typeArg = "mesh";
        }
        else if (HasTextureExtension(ext))
        {
            typeArg = "texture";
        }
        else
        {
            std::cerr << "Cannot infer type from extension: " << ext << "\n";
            std::cerr << "Use --type mesh|texture\n";
            return 1;
        }
    }

    bool success = false;
    if (typeArg == "mesh")
    {
        success = ImportMesh(inputPath, outputPath, extractTextures, extractMaterials);
    }
    else if (typeArg == "texture")
    {
        success = ImportTexture(inputPath, outputPath);
    }
    else
    {
        std::cerr << "Invalid --type value: " << typeArg << " (expected mesh or texture)\n";
        return 1;
    }

    return success ? 0 : 1;
}
