#pragma once

/// @file VulkanBindless.h
/// @brief Bindless descriptor system — texture array, transform SSBO, material SSBO.
/// @details Implements Phase 8 bindless resource management:
///
///   Set 0 — Bindless texture array (UPDATE_AFTER_BIND, PARTIALLY_BOUND):
///     Binding 0: combined_image_sampler[kMaxBindlessTextures]
///
///   Set 1 — Per-frame storage buffers (one descriptor set per frame in flight):
///     Binding 0: Transform SSBO  (mat4[kMaxTransforms])
///     Binding 1: Material SSBO   (GpuMaterial[kMaxMaterials])
///     Binding 7: DrawParameters SSBO (GpuDrawParameters[kMaxDrawRecords])
///
///   Push constants (vertex + fragment, offset=0, size=8):
///     uint transformIndex;   // Index into Transform SSBO
///     uint materialIndex;    // Index into Material SSBO
///
///   Pipeline layout: [set0: textures] [set1: SSBOs] + push constants
///
/// Usage:
///   bindless.Initialize(device, memory);
///   u32 texIdx = bindless.RegisterTexture(view, sampler, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
///   bindless.UpdateTransforms(frameIndex, transforms, count);
///   bindless.UpdateMaterials(frameIndex, materials, count);
///   // In BeginFrame after binding pipeline:
///   bindless.Bind(cmd, frameIndex);
///   // In draw call:
///   BindlessPushConstants pc{ .transformIndex=0, .materialIndex=0 };
///   vkCmdPushConstants(cmd, bindless.PipelineLayout(), ...);

#include "VulkanDescriptors.h"
#include "VulkanMemory.h"
#include <cstddef>
#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/Mat4x4.h>
#include <vulkan/vulkan.h>

namespace Genesis::Render
{

class VulkanDevice;
class VulkanMemory;

// ── GPU-Side Data Structures ────────────────────────────────────────────────

/// @brief Per-entity transform stored in the transform SSBO.
///
/// Stores both the model-view-projection and world model matrix so the
/// fragment shader can reconstruct world-space position and normals for
/// lighting and shadow calculations.
struct GpuTransform
{
    f32 mvp[16];     ///< Column-major viewProj * model.
    f32 model[16];   ///< Column-major model (world) matrix.
    u32 skinning[4]; ///< x=bone palette offset, y=bone count, z=skinning enabled.
    f32 windPhase;
    f32 windStrength;
    f32 windDirOffset;
    f32 windPad0;
    f32 windTime;
    f32 windSpeed;
    f32 windGlobalStrength;
    f32 windEnabled;
    f32 windDirection[2];
    f32 windPad1[2];
};
static_assert(sizeof(GpuTransform) == 192, "GpuTransform ABI must match GLSL std430 (192 bytes)");
static_assert(offsetof(GpuTransform, mvp) == 0, "GpuTransform.mvp ABI drift");
static_assert(offsetof(GpuTransform, model) == 64, "GpuTransform.model ABI drift");
static_assert(offsetof(GpuTransform, skinning) == 128, "GpuTransform.skinning ABI drift");
static_assert(offsetof(GpuTransform, windPhase) == 144, "GpuTransform.windPhase ABI drift");
static_assert(offsetof(GpuTransform, windStrength) == 148, "GpuTransform.windStrength ABI drift");
static_assert(offsetof(GpuTransform, windDirOffset) == 152, "GpuTransform.windDirOffset ABI drift");
static_assert(offsetof(GpuTransform, windPad0) == 156, "GpuTransform.windPad0 ABI drift");
static_assert(offsetof(GpuTransform, windTime) == 160, "GpuTransform.windTime ABI drift");
static_assert(offsetof(GpuTransform, windSpeed) == 164, "GpuTransform.windSpeed ABI drift");
static_assert(offsetof(GpuTransform, windGlobalStrength) == 168, "GpuTransform.windGlobalStrength ABI drift");
static_assert(offsetof(GpuTransform, windEnabled) == 172, "GpuTransform.windEnabled ABI drift");
static_assert(offsetof(GpuTransform, windDirection) == 176, "GpuTransform.windDirection ABI drift");
static_assert(offsetof(GpuTransform, windPad1) == 184, "GpuTransform.windPad1 ABI drift");

/// @brief Per-material data stored in the material SSBO.
struct GpuMaterial
{
    u32 textureIndex;   ///< Index into the bindless texture array.
    u32 materialType;   ///< 0 = Lit, 1 = Unlit.
    u32 alphaType;      ///< 0 = Opaque, 1 = Masked, 2 = Transparent.
    u32 materialFlags;  ///< bit 0 = two-sided lighting.
    f32 baseColor[4];   ///< RGBA multiplier applied to sampled texture color.
    f32 roughness;      ///< [0,1]
    f32 specular;       ///< [0,1]
    f32 metallic;       ///< [0,1]
    f32 alphaCutoff;    ///< Used when alphaType == Masked.
    u32 uvType;         ///< 0 = Repeat, 1 = Wrap.
    u32 pad1;           ///< Alignment pad for vec2 data below.
    f32 uvTiling[2];    ///< UV scale (x, y).
    f32 uvOffset[2];    ///< UV offset (x, y).
    f32 uvScrollSpeed[2];   ///< UV scroll speed (u/s, v/s).
    f32 uvRotationSpeed;    ///< UV rotation speed in radians per second.
    f32 windAmplitude;
    f32 windFrequency;
    f32 windStiffness;
    f32 emissiveColor[4]; ///< xyz = emissive tint, w = intensity multiplier.
    u32 emissiveTextureIndex; ///< Bindless texture; ~0u = sample albedo texture instead.
    u32 windEnabled;
    u32 windDistributionType;
    f32 windGustStrength;
    u32 foliageGradientEnabled;
    f32 foliageAlbedoInfluence;
    u32 foliageGradientPadding[2];
    f32 foliageRootColor[4];
    f32 foliageTipColor[4];
    f32 foliageGradientStrength;
    f32 foliageGradientPad[3];
};
static_assert(sizeof(GpuMaterial) == 192, "GpuMaterial ABI must match GLSL std430 (192 bytes)");
static_assert(offsetof(GpuMaterial, textureIndex) == 0, "GpuMaterial.textureIndex ABI drift");
static_assert(offsetof(GpuMaterial, materialType) == 4, "GpuMaterial.materialType ABI drift");
static_assert(offsetof(GpuMaterial, alphaType) == 8, "GpuMaterial.alphaType ABI drift");
static_assert(offsetof(GpuMaterial, materialFlags) == 12, "GpuMaterial.materialFlags ABI drift");
static_assert(offsetof(GpuMaterial, baseColor) == 16, "GpuMaterial.baseColor ABI drift");
static_assert(offsetof(GpuMaterial, roughness) == 32, "GpuMaterial.roughness ABI drift");
static_assert(offsetof(GpuMaterial, specular) == 36, "GpuMaterial.specular ABI drift");
static_assert(offsetof(GpuMaterial, metallic) == 40, "GpuMaterial.metallic ABI drift");
static_assert(offsetof(GpuMaterial, alphaCutoff) == 44, "GpuMaterial.alphaCutoff ABI drift");
static_assert(offsetof(GpuMaterial, uvType) == 48, "GpuMaterial.uvType ABI drift");
static_assert(offsetof(GpuMaterial, pad1) == 52, "GpuMaterial.pad1 ABI drift");
static_assert(offsetof(GpuMaterial, uvTiling) == 56, "GpuMaterial.uvTiling ABI drift");
static_assert(offsetof(GpuMaterial, uvOffset) == 64, "GpuMaterial.uvOffset ABI drift");
static_assert(offsetof(GpuMaterial, uvScrollSpeed) == 72, "GpuMaterial.uvScrollSpeed ABI drift");
static_assert(offsetof(GpuMaterial, uvRotationSpeed) == 80, "GpuMaterial.uvRotationSpeed ABI drift");
static_assert(offsetof(GpuMaterial, windAmplitude) == 84, "GpuMaterial.windAmplitude ABI drift");
static_assert(offsetof(GpuMaterial, windFrequency) == 88, "GpuMaterial.windFrequency ABI drift");
static_assert(offsetof(GpuMaterial, windStiffness) == 92, "GpuMaterial.windStiffness ABI drift");
static_assert(offsetof(GpuMaterial, emissiveColor) == 96, "GpuMaterial.emissiveColor ABI drift");
static_assert(offsetof(GpuMaterial, emissiveTextureIndex) == 112, "GpuMaterial.emissiveTextureIndex ABI drift");
static_assert(offsetof(GpuMaterial, windEnabled) == 116, "GpuMaterial.windEnabled ABI drift");
static_assert(offsetof(GpuMaterial, windDistributionType) == 120, "GpuMaterial.windDistributionType ABI drift");
static_assert(offsetof(GpuMaterial, windGustStrength) == 124, "GpuMaterial.windGustStrength ABI drift");
static_assert(offsetof(GpuMaterial, foliageGradientEnabled) == 128, "GpuMaterial.foliageGradientEnabled ABI drift");
static_assert(offsetof(GpuMaterial, foliageAlbedoInfluence) == 132, "GpuMaterial.foliageAlbedoInfluence ABI drift");
static_assert(offsetof(GpuMaterial, foliageGradientPadding) == 136, "GpuMaterial.foliageGradientPadding ABI drift");
static_assert(offsetof(GpuMaterial, foliageRootColor) == 144, "GpuMaterial.foliageRootColor ABI drift");
static_assert(offsetof(GpuMaterial, foliageTipColor) == 160, "GpuMaterial.foliageTipColor ABI drift");
static_assert(offsetof(GpuMaterial, foliageGradientStrength) == 176, "GpuMaterial.foliageGradientStrength ABI drift");
static_assert(offsetof(GpuMaterial, foliageGradientPad) == 180, "GpuMaterial.foliageGradientPad ABI drift");

/// @brief Per-draw editor selection metadata stored in the selection SSBO.
struct GpuSelectionMetadata
{
    u32 objectId = 0;
    u32 flags = 0;
    u32 pad0 = 0;
    u32 pad1 = 0;
};

/// @brief Per-draw indirection record that maps draw order to stable data tables.
struct GpuDrawParameters
{
    static constexpr u32 kMaxTerrainPaintLayers = 4u;
    static constexpr u32 kMaxTerrainSplatMaps = 1u;
    static constexpr u32 kMaxGrassFloatParameters = 4u;
    static constexpr u32 kMaxGrassVectorParameters = 4u;
    static constexpr u32 kMaxGrassTextureParameters = 4u;

    u32 materialIndex = 0;
    u32 selectionIndex = 0;
    u32 terrainPaintLayerCount = 0;
    u32 terrainSplatMapCount = 0;
    u32 terrainSplatTextureIndices[kMaxTerrainSplatMaps] = {};
    u32 terrainLayerAlbedoTextureIndices[kMaxTerrainPaintLayers] = {};
    u32 terrainLayerNormalTextureIndices[kMaxTerrainPaintLayers] = {};
    u32 terrainLayerOrmTextureIndices[kMaxTerrainPaintLayers] = {};
    u32 terrainLayerPadding[3] = {};
    f32 terrainLayerBaseColors[kMaxTerrainPaintLayers][4] = {};
    f32 terrainLayerTiling[kMaxTerrainPaintLayers] = {};
    u32 grassRenderEnabled = 0u;
    u32 grassShaderAssetHigh = 0u;
    u32 grassShaderAssetLow = 0u;
    u32 grassFloatCount = 0u;
    u32 grassVectorCount = 0u;
    u32 grassTextureCount = 0u;
    u32 grassPadding[2] = {};
    f32 grassFloatValues[kMaxGrassFloatParameters] = {};
    f32 grassVectorValues[kMaxGrassVectorParameters][4] = {};
    u32 grassTextureIndices[kMaxGrassTextureParameters] = {};
};
static_assert(sizeof(GpuDrawParameters) == 288, "GpuDrawParameters ABI must match GLSL std430 (288 bytes)");
static_assert(offsetof(GpuDrawParameters, materialIndex) == 0, "GpuDrawParameters.materialIndex ABI drift");
static_assert(offsetof(GpuDrawParameters, selectionIndex) == 4, "GpuDrawParameters.selectionIndex ABI drift");
static_assert(offsetof(GpuDrawParameters, terrainPaintLayerCount) == 8, "GpuDrawParameters.terrainPaintLayerCount ABI drift");
static_assert(offsetof(GpuDrawParameters, terrainSplatMapCount) == 12, "GpuDrawParameters.terrainSplatMapCount ABI drift");
static_assert(offsetof(GpuDrawParameters, terrainSplatTextureIndices) == 16, "GpuDrawParameters.terrainSplatTextureIndices ABI drift");
static_assert(offsetof(GpuDrawParameters, terrainLayerAlbedoTextureIndices) == 20, "GpuDrawParameters.terrainLayerAlbedoTextureIndices ABI drift");
static_assert(offsetof(GpuDrawParameters, terrainLayerNormalTextureIndices) == 36, "GpuDrawParameters.terrainLayerNormalTextureIndices ABI drift");
static_assert(offsetof(GpuDrawParameters, terrainLayerOrmTextureIndices) == 52, "GpuDrawParameters.terrainLayerOrmTextureIndices ABI drift");
static_assert(offsetof(GpuDrawParameters, terrainLayerPadding) == 68, "GpuDrawParameters.terrainLayerPadding ABI drift");
static_assert(offsetof(GpuDrawParameters, terrainLayerBaseColors) == 80, "GpuDrawParameters.terrainLayerBaseColors ABI drift");
static_assert(offsetof(GpuDrawParameters, terrainLayerTiling) == 144, "GpuDrawParameters.terrainLayerTiling ABI drift");
static_assert(offsetof(GpuDrawParameters, grassRenderEnabled) == 160, "GpuDrawParameters.grassRenderEnabled ABI drift");
static_assert(offsetof(GpuDrawParameters, grassShaderAssetHigh) == 164, "GpuDrawParameters.grassShaderAssetHigh ABI drift");
static_assert(offsetof(GpuDrawParameters, grassShaderAssetLow) == 168, "GpuDrawParameters.grassShaderAssetLow ABI drift");
static_assert(offsetof(GpuDrawParameters, grassFloatCount) == 172, "GpuDrawParameters.grassFloatCount ABI drift");
static_assert(offsetof(GpuDrawParameters, grassVectorCount) == 176, "GpuDrawParameters.grassVectorCount ABI drift");
static_assert(offsetof(GpuDrawParameters, grassTextureCount) == 180, "GpuDrawParameters.grassTextureCount ABI drift");
static_assert(offsetof(GpuDrawParameters, grassPadding) == 184, "GpuDrawParameters.grassPadding ABI drift");
static_assert(offsetof(GpuDrawParameters, grassFloatValues) == 192, "GpuDrawParameters.grassFloatValues ABI drift");
static_assert(offsetof(GpuDrawParameters, grassVectorValues) == 208, "GpuDrawParameters.grassVectorValues ABI drift");
static_assert(offsetof(GpuDrawParameters, grassTextureIndices) == 272, "GpuDrawParameters.grassTextureIndices ABI drift");

/// @brief Per-frame TAA camera reprojection payload.
/// @details Used by TAA to generate stable motion/reprojection using
///          unjittered matrices while rasterization uses jittered projection.
struct GpuTaaData
{
    f32 currentViewProjJittered[16];
    f32 currentViewProjUnjittered[16];
    f32 previousViewProjUnjittered[16];
    f32 jitterNdc[4]; ///< x/y = current jitter NDC, z/w reserved.
};

/// @brief Maximum number of shadow cascades supported.
static constexpr u32 kMaxShadowCascades = 4;
static constexpr u32 kMaxPointLights = 32;
static constexpr u32 kMaxSpotLights = 32;
static constexpr u32 kLightTileSize = 16;
static constexpr u32 kMaxLightTilesX = 160;
static constexpr u32 kMaxLightTilesY = 90;
static constexpr u32 kMaxLightTiles = kMaxLightTilesX * kMaxLightTilesY;

/// @brief Per-frame scene-wide data uploaded to the scene data SSBO.
///
/// Contains camera, lighting, and shadow information consumed by the
/// fragment shader for directional lighting and cascaded shadow mapping.
struct GpuSceneData
{
    f32 viewMatrix[16];          ///< Camera view matrix.
    f32 projMatrix[16];          ///< Camera projection matrix.
    f32 viewProjMatrix[16];      ///< Camera viewProj matrix.
    f32 cameraPosition[4];       ///< xyz = world position, w = unused.

    f32 lightDirection[4];       ///< xyz = normalized direction, w = intensity.
    f32 lightColor[4];           ///< rgb = color, a = cast shadows (1.0 or 0.0).
    f32 skylightColorIntensity[4]; ///< rgb = color, w = intensity.

    f32 cascadeViewProj[kMaxShadowCascades][16];  ///< Light VP per cascade.
    f32 cascadeSplits[4];        ///< View-space split distances for 4 cascades.
    f32 shadowParams[4];         ///< x = shadow tex index, y = bias, z = atlas size, w = normal bias.
    f32 shadowCascadeCount[4];   ///< x = num cascades, yzw = unused.
    f32 rtShadowParams[4];       ///< x = RT shadow tex index, y = RT enabled flag, z = RT range, w = min remap visibility.
    f32 rtShadowViewProj[16];    ///< View-projection matrix matching the RT shadow mask frame.
    f32 editorSelectionColor[4]; ///< rgb = outline color, a = selection enabled.
    f32 editorSelectionParams[4];///< x = outline thickness in pixels, yzw = reserved.

    f32 localLightCounts[4]; ///< x = point count, y = spot count, z/w reserved.
    f32 pointPosRadius[kMaxPointLights][4];      ///< xyz = position, w = radius.
    f32 pointColorIntensity[kMaxPointLights][4]; ///< rgb = color, w = intensity.
    f32 spotPosRange[kMaxSpotLights][4];         ///< xyz = position, w = range.
    f32 spotDirCosOuter[kMaxSpotLights][4];      ///< xyz = direction, w = cos(outerAngle).
    f32 spotColorIntensity[kMaxSpotLights][4];   ///< rgb = color, w = intensity.
    f32 spotConeParams[kMaxSpotLights][4];       ///< x = 1/max(cosInner-cosOuter, eps), yzw reserved.

    u32 tileConfig[4];                            ///< x=tilesX, y=tilesY, z=tileSizePx, w=enabled.
    u32 tilePointMasks[kMaxLightTiles];          ///< bitmask of affecting point lights per tile.
    u32 tileSpotMasks[kMaxLightTiles];           ///< bitmask of affecting spot lights per tile.

    f32 skyboxGradientTop[4];       ///< rgb = top color.
    f32 skyboxGradientHorizon[4];   ///< rgb = horizon color.
    f32 skyboxGradientBottom[4];    ///< rgb = bottom color.
    f32 skyboxParams[4];            ///< x = mode, y = gradient exponent, z = cubemap exposure, w = ambient intensity.
    u32 skyboxCubemapFacesA[4];     ///< +X, -X, +Y, -Y texture indices.
    u32 skyboxCubemapFacesB[4];     ///< +Z, -Z texture indices.
    f32 skyboxCubemapTintAmbient[4];///< rgb = cubemap tint, a = reserved.
    f32 skyboxAmbientColor[4];      ///< rgb = ambient fallback color, a = reserved.

    u32 iblDiffuseFacesA[4];        ///< +X, -X, +Y, -Y irradiance source faces.
    u32 iblDiffuseFacesB[4];        ///< +Z, -Z irradiance source faces.
    u32 iblSpecularFacesA[4];       ///< +X, -X, +Y, -Y prefiltered specular faces.
    u32 iblSpecularFacesB[4];       ///< +Z, -Z prefiltered specular faces.
    f32 iblTintIntensity[4];        ///< rgb = skylight tint/color, a = intensity multiplier.
    u32 iblParams[4];               ///< x = enabled, y = source mode, z = brdfLut texture index, w = reserved.
    f32 ssaoParams[4];              ///< x = enabled (0/1), y = radius, z = bias, w = intensity.
    u32 deferredGBufferA[4];        ///< x=albedoAO, y=normal, z=metallic, w=roughness texture indices.
    u32 deferredGBufferB[4];        ///< x=emissive, y=depth, z=material metadata, w=reserved.
    f32 postProcessParamsA[4];      ///< x=fog enabled, y=fog density, z=exposure mode (0=off,1=manual,2=auto), w=exposure/auto compensation.
    f32 postProcessParamsB[4];      ///< x=tone enabled, y=gamma enabled, z=gamma, w=saturation.
    f32 postProcessParamsC[4];      ///< rgb=fog color, a=color grading enabled.
    f32 postProcessParamsD[4];      ///< x=bloom enabled, y=bloom threshold, z=bloom intensity, w=reserved.
};

/// @brief Push constants for a single draw call.
struct BindlessPushConstants
{
    u32 transformIndex;   ///< Index into the transform SSBO.
    u32 materialIndex;    ///< Index into the material SSBO.
    u32 auxIndex0;        ///< Optional extra texture/index payload.
    u32 auxIndex1;        ///< Optional extra texture/index payload.
    u32 packed0;          ///< Optional packed parameters.
    u32 packed1;          ///< Optional packed parameters.
    u32 flags;            ///< Optional bitfield flags.
    u32 reserved;         ///< Reserved for future passes.
};

static_assert(sizeof(BindlessPushConstants) == 32, "BindlessPushConstants must be 32 bytes");

// ── Constants ────────────────────────────────────────────────────────────────

static constexpr u32 kMaxBindlessTextures = 1024;   ///< Bindless texture array size.
static constexpr u32 kMaxTransforms       = 4096;   ///< Max entities per frame.
static constexpr u32 kMaxDrawRecords      = 4096;   ///< Max draw indirection records per frame.
static constexpr u32 kMaxMaterials        = 4096;   ///< Max unique materials.
static constexpr u32 kMaxBoneMatrices     = 16384;  ///< Max skinned bone matrices per frame.

// ── VulkanBindless ───────────────────────────────────────────────────────────

/// @brief Bindless descriptor system — owns set 0 (textures) and set 1 (SSBOs).
///
/// Provides the pipeline layout used by all bindless shaders and manages
/// the update-after-bind texture array plus the per-frame SSBO descriptor sets.
class VulkanBindless
{
public:
    VulkanBindless() = default;
    ~VulkanBindless();

    VulkanBindless(const VulkanBindless&) = delete;
    VulkanBindless& operator=(const VulkanBindless&) = delete;

    /// @brief Initializes the bindless system: layouts, pools, sets, and GPU buffers.
    [[nodiscard]] bool Initialize(VulkanDevice* device, VulkanMemory* memory);

    /// @brief Destroys all Vulkan resources owned by the bindless system.
    void Shutdown();

    // ── Texture Management (Set 0) ──────────────────────────────────────────

    /// @brief Registers a texture in the bindless array.
    /// @param imageView  Image view for the texture.
    /// @param sampler    Sampler to pair with the image.
    /// @param layout     Current image layout (usually VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL).
    /// @return Slot index to pass as `textureIndex` in GpuMaterial, or kInvalidIndex on failure.
    [[nodiscard]] u32 RegisterTexture(
        VkImageView    imageView,
        VkSampler      sampler,
        VkImageLayout  layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    /// @brief Rewrites an existing texture slot in the bindless array.
    /// @details Intended for renderer-owned bindings when the slot identity must stay stable.
    void UpdateTexture(
        u32            index,
        VkImageView    imageView,
        VkSampler      sampler,
        VkImageLayout  layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    /// @brief Releases a texture slot so it can be reused.
    void UnregisterTexture(u32 index);

    // ── SSBO Updates (Set 1, per frame) ────────────────────────────────────

    /// @brief Uploads transform data to the per-frame transform SSBO.
    void UpdateTransforms(u32 frameIndex, const GpuTransform* transforms, u32 count);
    void UpdateTransformsRange(u32 frameIndex, u32 firstIndex, const GpuTransform* transforms, u32 count);

    /// @brief Uploads material data to the per-frame material SSBO.
    void UpdateMaterials(u32 frameIndex, const GpuMaterial* materials, u32 count);
    void UpdateMaterialsRange(u32 frameIndex, u32 firstIndex, const GpuMaterial* materials, u32 count);

    /// @brief Uploads scene-wide data (camera, lighting, shadows) to the per-frame SSBO.
    void UpdateSceneData(u32 frameIndex, const GpuSceneData& sceneData);

    /// @brief Uploads per-draw editor selection metadata to the per-frame SSBO.
    void UpdateSelectionMetadata(u32 frameIndex, const GpuSelectionMetadata* metadata, u32 count);

    /// @brief Uploads per-draw material/selection indirection records to the per-frame SSBO.
    void UpdateDrawParameters(u32 frameIndex, const GpuDrawParameters* drawParameters, u32 count);
    void UpdateDrawParametersRange(u32 frameIndex, u32 firstIndex, const GpuDrawParameters* drawParameters, u32 count);

    /// @brief Uploads per-frame TAA reprojection data.
    void UpdateTaaData(u32 frameIndex, const GpuTaaData& taaData);

    /// @brief Uploads per-frame skinning bone matrices.
    void UpdateBoneMatrices(u32 frameIndex, const Mat4x4* boneMatrices, u32 count);

    /// @brief Updates per-frame TLAS descriptor used by fragment ray queries.
    void UpdateRTAccelerationStructure(u32 frameIndex, VkAccelerationStructureKHR tlas);

    // ── Frame Binding ───────────────────────────────────────────────────────

    /// @brief Binds both descriptor sets (set 0 + set 1) to the given command buffer.
    void Bind(VkCommandBuffer cmd, u32 frameIndex) const;

    // ── Accessors ───────────────────────────────────────────────────────────

    [[nodiscard]] VkPipelineLayout      PipelineLayout()    const { return m_pipelineLayout; }
    [[nodiscard]] VkDescriptorSetLayout Set0Layout()        const { return m_set0Layout; }
    [[nodiscard]] VkDescriptorSetLayout Set1Layout()        const { return m_set1Layout; }
    [[nodiscard]] VkDescriptorSet       Set0()              const { return m_set0; }
    [[nodiscard]] VkDescriptorSet       Set1(u32 frameIndex) const;
    [[nodiscard]] bool                  TryGetTextureBinding(
        u32 index,
        VkImageView& outImageView,
        VkSampler& outSampler,
        VkImageLayout& outLayout) const;
    [[nodiscard]] VkSampler             DefaultSampler() const { return m_defaultSampler; }
    [[nodiscard]] bool                  IsInitialized()     const { return m_pipelineLayout != VK_NULL_HANDLE; }

private:
    [[nodiscard]] bool CreateLayouts();
    [[nodiscard]] bool CreatePipelineLayout();
    [[nodiscard]] bool CreatePools();
    [[nodiscard]] bool AllocateSets();
    [[nodiscard]] bool CreateSsboBuffers();
    [[nodiscard]] bool CreateDefaultSampler();
    void WriteTextureSlot(
        u32            index,
        VkImageView    imageView,
        VkSampler      sampler,
        VkImageLayout  layout) const;

    VulkanDevice*  m_device = nullptr;
    VulkanMemory*  m_memory = nullptr;

    // ── Descriptor set layouts ──────────────────────────────────────────────
    VkDescriptorSetLayout m_set0Layout = VK_NULL_HANDLE;   ///< Bindless texture array layout.
    VkDescriptorSetLayout m_set1Layout = VK_NULL_HANDLE;   ///< SSBO layout.

    // ── Pipeline layout ─────────────────────────────────────────────────────
    VkPipelineLayout m_pipelineLayout = VK_NULL_HANDLE;

    // ── Descriptor pools ────────────────────────────────────────────────────
    VulkanDescriptorPool m_bindlessPool;    ///< UPDATE_AFTER_BIND pool for set 0.
    VulkanDescriptorPool m_ssboPool;        ///< Normal pool for set 1.

    // ── Descriptor sets ─────────────────────────────────────────────────────
    VkDescriptorSet m_set0 = VK_NULL_HANDLE;                          ///< Global bindless texture set.
    VkDescriptorSet m_set1[kMaxFramesInFlight]{};                     ///< Per-frame SSBO sets.

    // ── SSBO buffers (host-visible, persistently mapped) ────────────────────
    VulkanBuffer m_transformBuffers[kMaxFramesInFlight]{};
    VulkanBuffer m_materialBuffers[kMaxFramesInFlight]{};
    VulkanBuffer m_sceneDataBuffers[kMaxFramesInFlight]{};
    VulkanBuffer m_selectionBuffers[kMaxFramesInFlight]{};
    VulkanBuffer m_drawParameterBuffers[kMaxFramesInFlight]{};
    VulkanBuffer m_taaDataBuffers[kMaxFramesInFlight]{};
    VulkanBuffer m_boneBuffers[kMaxFramesInFlight]{};

    // ── Default sampler ─────────────────────────────────────────────────────
    VkSampler m_defaultSampler = VK_NULL_HANDLE;

    // ── Texture slot tracking ────────────────────────────────────────────────
    // Simple free-list: track which slots are occupied.
    u32  m_textureSlotUsed[kMaxBindlessTextures / 32]{};   ///< Bitmask of used slots.
    u32  m_textureCount = 0;
    VkImageView   m_textureViews[kMaxBindlessTextures]{};
    VkSampler     m_textureSamplers[kMaxBindlessTextures]{};
    VkImageLayout m_textureLayouts[kMaxBindlessTextures]{};
};

} // namespace Genesis::Render
