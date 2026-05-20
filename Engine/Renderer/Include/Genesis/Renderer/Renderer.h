#pragma once

/// @file Renderer.h
/// @brief Public renderer interface — Init, BeginFrame, EndFrame, Present.
/// @details The Renderer is the sole public API for GPU rendering. No Vulkan
///          types are exposed. All GPU resources are accessed through opaque
///          handles (GPUBufferHandle, TextureHandle, PipelineHandle, etc.).
///
///          Internally backed by the Vulkan backend. Triple-buffered (3 frames
///          in flight). Zero allocations during per-frame rendering.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/Mat4x4.h>
#include <Genesis/Core/Math/Vec2.h>
#include <Genesis/Core/Math/Vec3.h>
#include <Genesis/Core/Math/Vec4.h>
#include <Genesis/Core/Containers/Span.h>
#include <Genesis/Renderer/RHI.h>
#include <Genesis/Renderer/ShadowTypes.h>

#include <vector>

struct GLFWwindow;

namespace Genesis::Render
{

enum class AntiAliasingMode : int
{
    None = 0,
    FXAA = 1,
    TAA = 2,
    SMAA = 3,
    MSAA = 4,
    MSAA2x = 4,
    MSAA4x = 7,
    MSAA8x = 8,
};

enum class EditorSelectionDebugView : u8
{
    None = 0,
    IdBuffer,
    Mask,
};

enum class EditorViewportDebugView : u8
{
    SceneColor = 0,
    HdrScene,
    Wireframe,
    EdgedFaces,
    Depth,
    GBufferAlbedoAo,
    GBufferNormal,
    GBufferMetallic,
    GBufferRoughness,
    GBufferEmissive,
    SSAORaw,
    SSAOBlur,
    Bloom,
    BloomTexture,
    SelectionEdge,
};

struct EditorSelectionRenderConfig
{
    bool                     enabled = false;
    Vec3                     outlineColor = Vec3(0.95f, 0.65f, 0.15f);
    f32                      outlineThickness = 2.0f;
    EditorSelectionDebugView debugView = EditorSelectionDebugView::None;
    bool                     useSelectionRect = false;
    u32                      selectionRectX = 0;
    u32                      selectionRectY = 0;
    u32                      selectionRectWidth = 0;
    u32                      selectionRectHeight = 0;
};

struct WindSettings
{
    bool enabled = true;
    bool freezeTime = false;
    f32  speed = 1.0f;
    f32  strength = 1.0f;
    Vec2 direction = Vec2(1.0f, 0.0f);
};

struct EditorWireCubeMeshDesc
{
    Span<const Vec3> vertices{};
    Span<const u16>  indices{};
};

enum class EditorWirePrimitive : u8
{
    Cube = 0,
    Sphere,
    Capsule,
    Cylinder,
    Cone,
    Hemisphere,
    Grid,
    TerrainBrush,
};

struct EditorWireMeshDesc
{
    Span<const Vec3> vertices{};
    Span<const u16>  indices{};
};

struct EditorBoundsDrawDesc
{
    Mat4x4 transform = Mat4x4::Identity();
    Vec3   color = Vec3(1.0f, 0.7f, 0.2f);
};

struct EditorWireDrawDesc
{
    EditorWirePrimitive primitive = EditorWirePrimitive::Cube;
    Mat4x4              transform = Mat4x4::Identity();
    Vec3                color = Vec3(1.0f, 0.7f, 0.2f);
};

/// @brief Renderer configuration passed at initialization.
struct RendererDesc
{
    GLFWwindow* window = nullptr;   ///< GLFW window for surface creation.
    u32         width  = 1280;      ///< Initial framebuffer width.
    u32         height = 720;       ///< Initial framebuffer height.
};

/// @brief CPU-side mesh payload used to ensure scene-mesh residency before draw submission.
struct BindlessMeshResidentDesc
{
    u64            meshKey = 0;
    u64            sharedIndexBufferKey = 0;
    Span<const u8> vertexData{};
    Span<const u8> indexData{};
    u32            vertexStride = 0;
    u32            indexElementSize = 0;
};

/// @brief CPU-side draw packet for bindless scene mesh submission.
struct BindlessMeshDrawDesc
{
    static constexpr u32 kMaxTerrainPaintLayers = 4u;
    static constexpr u32 kMaxTerrainSplatMaps = 1u;
    static constexpr u32 kMaxGrassFloatParameters = 4u;
    static constexpr u32 kMaxGrassVectorParameters = 4u;
    static constexpr u32 kMaxGrassTextureParameters = 4u;

    enum class MaterialType : u32
    {
        Lit = 0,
        Unlit = 1,
        Translucent = 2,
    };

    enum class AlphaType : u32
    {
        Opaque = 0,
        Masked = 1,
        Transparent = 2,
    };

    enum class UVType : u32
    {
        Repeat = 0,
        Wrap = 1,
    };

    enum class WindDistributionType : u32
    {
        VertexColor = 0,
        Uniform = 1,
        Gradient = 2,
        Random = 3,
    };

    enum class DebugDrawMode : u32
    {
        None = 0,
        Wireframe = 1,
        EdgedFaces = 2,
    };

    u64             meshKey = 0;
    Span<const u8>  vertexData;
    Span<const u8>  indexData;
    u32             vertexStride = 0;
    u32             indexElementSize = 0;
    u32             indexOffset = 0;
    u32             indexCount = 0;
    u64             sharedIndexBufferKey = 0;
    bool            enableSkinning = false;
    u32             bonePaletteOffset = 0;
    u32             boneCount = 0;
    Mat4x4          model = Mat4x4::Identity();
    Mat4x4          rayTracingModel = Mat4x4::Identity();
    bool            hasRayTracingModelOverride = false;
    u32             textureIndex = 0;
    Vec4            baseColor = Vec4::One();
    MaterialType    materialType = MaterialType::Lit;
    f32             roughness = 0.5f;
    f32             specular = 0.5f;
    f32             metallic = 0.0f;
    bool            twoSided = false;
    AlphaType       alphaType = AlphaType::Opaque;
    f32             alphaCutoff = 0.5f;
    UVType          uvType = UVType::Repeat;
    Vec2            uvTiling = Vec2::One();
    Vec2            uvOffset = Vec2::Zero();
    Vec2            uvScrollSpeed = Vec2::Zero();
    f32             uvRotationSpeed = 0.0f;
    Vec3            emissiveColor = Vec3::Zero();
    f32             emissiveIntensity = 1.0f;
    u32             emissiveTextureIndex = Genesis::kInvalidIndex;
    bool            windEnabled = false;
    WindDistributionType windDistributionType = WindDistributionType::VertexColor;
    f32             windAmplitude = 0.04f;
    f32             windFrequency = 1.0f;
    f32             windStiffness = 0.35f;
    f32             windGustStrength = 0.20f;
    bool            foliageGradientEnabled = false;
    Vec3            foliageRootColor = Vec3(0.20f, 0.25f, 0.05f);
    Vec3            foliageTipColor = Vec3(0.55f, 0.65f, 0.12f);
    f32             foliageGradientStrength = 1.0f;
    f32             foliageAlbedoInfluence = 1.0f;
    bool            useTerrainPipeline = false;
    u32             terrainPaintLayerCount = 0;
    u32             terrainSplatMapCount = 0;
    u32             terrainSplatTextureIndices[kMaxTerrainSplatMaps] = {};
    u32             terrainLayerAlbedoTextureIndices[kMaxTerrainPaintLayers] = {};
    u32             terrainLayerNormalTextureIndices[kMaxTerrainPaintLayers] = {};
    u32             terrainLayerOrmTextureIndices[kMaxTerrainPaintLayers] = {};
    Vec4            terrainLayerBaseColors[kMaxTerrainPaintLayers] = {};
    f32             terrainLayerTiling[kMaxTerrainPaintLayers] = {};
    bool            grassRenderEnabled = false;
    u32             grassShaderAssetHigh = 0u;
    u32             grassShaderAssetLow = 0u;
    u32             grassFloatCount = 0u;
    f32             grassFloatValues[kMaxGrassFloatParameters] = {};
    u32             grassVectorCount = 0u;
    Vec4            grassVectorValues[kMaxGrassVectorParameters] = {};
    u32             grassTextureCount = 0u;
    u32             grassTextureIndices[kMaxGrassTextureParameters] = {};
    bool            castShadows = true;
    bool            isFoliage = false;
    DebugDrawMode   debugDrawMode = DebugDrawMode::None;
    u32             editorSelectionObjectId = 0;
    u32             editorSelectionFlags = 0;
};

struct GrassRenderBatchDesc
{
    using MaterialType = BindlessMeshDrawDesc::MaterialType;
    using AlphaType = BindlessMeshDrawDesc::AlphaType;
    using UVType = BindlessMeshDrawDesc::UVType;
    using WindDistributionType = BindlessMeshDrawDesc::WindDistributionType;

    u64             meshHandle = 0;
    u64             materialHandle = 0;
    u64             shaderHandle = 0;

    u64             meshKey = 0;
    Span<const u8>  vertexData{};
    Span<const u8>  indexData{};
    u32             vertexStride = 0;
    u32             indexElementSize = 0;
    u64             sharedIndexBufferKey = 0;

    u32             textureIndex = 0;
    Vec4            baseColor = Vec4::One();
    MaterialType    materialType = MaterialType::Lit;
    f32             roughness = 0.5f;
    f32             specular = 0.5f;
    f32             metallic = 0.0f;
    bool            twoSided = false;
    AlphaType       alphaType = AlphaType::Opaque;
    f32             alphaCutoff = 0.5f;
    UVType          uvType = UVType::Repeat;
    Vec2            uvTiling = Vec2::One();
    Vec2            uvOffset = Vec2::Zero();
    Vec2            uvScrollSpeed = Vec2::Zero();
    f32             uvRotationSpeed = 0.0f;
    Vec3            emissiveColor = Vec3::Zero();
    f32             emissiveIntensity = 1.0f;
    u32             emissiveTextureIndex = Genesis::kInvalidIndex;
    bool            windEnabled = false;
    WindDistributionType windDistributionType = WindDistributionType::VertexColor;
    f32             windAmplitude = 0.04f;
    f32             windFrequency = 1.0f;
    f32             windStiffness = 0.35f;
    f32             windGustStrength = 0.20f;
    bool            foliageGradientEnabled = false;
    Vec3            foliageRootColor = Vec3(0.20f, 0.25f, 0.05f);
    Vec3            foliageTipColor = Vec3(0.55f, 0.65f, 0.12f);
    f32             foliageGradientStrength = 1.0f;
    f32             foliageAlbedoInfluence = 1.0f;
    bool            debugDisableWind = false;
    bool            debugForceSimpleWind = false;

    u32             grassShaderAssetHigh = 0u;
    u32             grassShaderAssetLow = 0u;
    u32             grassFloatCount = 0u;
    f32             grassFloatValues[BindlessMeshDrawDesc::kMaxGrassFloatParameters] = {};
    u32             grassVectorCount = 0u;
    Vec4            grassVectorValues[BindlessMeshDrawDesc::kMaxGrassVectorParameters] = {};
    u32             grassTextureCount = 0u;
    u32             grassTextureIndices[BindlessMeshDrawDesc::kMaxGrassTextureParameters] = {};

    u64             batchKey = 0ull;
    u64             uploadRevision = 0ull;
    Span<const Mat4x4> instances{};

    u32             indexCount = 0;
    u32             firstIndex = 0;
    i32             vertexOffset = 0;
    bool            castShadows = false;
};

struct ProceduralGrassChunkDispatchGPU
{
    i32 chunkX = 0;
    i32 chunkZ = 0;
    u32 grassTypeIndex = 0u;
    u32 lodIndex = 0u;
    u32 cellsPerChunk = 0u;
    u32 candidatesPerAxis = 0u;
    f32 densityMultiplier = 1.0f;
    f32 jitterMultiplier = 1.0f;
    f32 minScale = 1.0f;
    f32 maxScale = 1.0f;
    u32 maxInstancesForChunk = 0u;
    u32 chunkInstanceBaseOffset = 0u;
};

struct ProceduralGrassTypeGPU
{
    u32 seed = 0u;
    u32 candidatesPerAxis = 0u;
    u32 densityMapTextureIndex = Genesis::kInvalidIndex;
    u32 terrainLayerMaskCount = 0u;

    f32 cellSize = 1.0f;
    f32 density = 1.0f;
    f32 cullDistance = 0.0f;
    f32 jitterStrength = 0.0f;

    f32 patchScale = 0.0f;
    f32 patchThreshold = 0.0f;
    f32 minScale = 1.0f;
    f32 maxScale = 1.0f;
    f32 minHeight = -1000.0f;

    f32 maxHeight = 1000.0f;
    f32 minSlope = 0.0f;
    f32 maxSlope = 90.0f;
    f32 surfaceOffset = 0.0f;

    i32 terrainLayerIndices[4] = { -1, -1, -1, -1 };
    f32 terrainLayerMinWeights[4] = {};
    f32 terrainLayerInfluences[4] = {};
    u32 terrainLayerModes[4] = {};

    u32 layerBlendMode = 0u;
    u32 spawnMode = 0u;
    u32 inclusionMaskTextureIndex = Genesis::kInvalidIndex;
    u32 exclusionMaskTextureIndex = Genesis::kInvalidIndex;
    u32 alignToSurface = 1u;
    u32 randomYaw = 1u;
    f32 cellRandomOffsetStrength = 0.5f;
    f32 cellRotationRangeDegrees = 180.0f;
    f32 densityVariationScale = 0.035f;
    f32 densityVariationStrength = 0.35f;
};

struct ProceduralGrassGpuBatchDesc
{
    GrassRenderBatchDesc draw{};
    Span<const ProceduralGrassChunkDispatchGPU> dispatchChunks{};
    ProceduralGrassTypeGPU type{};

    Mat4x4 terrainWorld = Mat4x4::Identity();
    f32 terrainWidth = 1.0f;
    f32 terrainLength = 1.0f;
    f32 terrainMaxHeight = 1.0f;
    f32 cameraLocalX = 0.0f;
    f32 cameraLocalZ = 0.0f;
    f32 fadeDistance = 0.0f;
    f32 lodStartDistance = 0.0f;
    f32 lodEndDistance = 0.0f;

    u32 terrainHeightTextureIndex = Genesis::kInvalidIndex;
    u32 terrainWeightTextureIndex = Genesis::kInvalidIndex;
    u32 maxGeneratedInstances = 0u;
    u64 generationRevision = 0ull;
};

struct FoliageHismDrawDesc
{
    using MaterialType = BindlessMeshDrawDesc::MaterialType;
    using AlphaType = BindlessMeshDrawDesc::AlphaType;
    using UVType = BindlessMeshDrawDesc::UVType;
    using WindDistributionType = BindlessMeshDrawDesc::WindDistributionType;

    u64             batchKey = 0ull;
    u64             uploadRevision = 0ull;

    u64             meshHandle = 0;
    u64             materialHandle = 0;
    u64             shaderHandle = 0;

    u64             meshKey = 0;
    Span<const u8>  vertexData{};
    Span<const u8>  indexData{};
    u32             vertexStride = 0;
    u32             indexElementSize = 0;
    u64             sharedIndexBufferKey = 0;

    u32             textureIndex = 0;
    Vec4            baseColor = Vec4::One();
    MaterialType    materialType = MaterialType::Lit;
    f32             roughness = 0.5f;
    f32             specular = 0.5f;
    f32             metallic = 0.0f;
    bool            twoSided = false;
    AlphaType       alphaType = AlphaType::Opaque;
    f32             alphaCutoff = 0.5f;
    UVType          uvType = UVType::Repeat;
    Vec2            uvTiling = Vec2::One();
    Vec2            uvOffset = Vec2::Zero();
    Vec2            uvScrollSpeed = Vec2::Zero();
    f32             uvRotationSpeed = 0.0f;
    Vec3            emissiveColor = Vec3::Zero();
    f32             emissiveIntensity = 1.0f;
    u32             emissiveTextureIndex = Genesis::kInvalidIndex;
    bool            windEnabled = false;
    WindDistributionType windDistributionType = WindDistributionType::VertexColor;
    f32             windAmplitude = 0.04f;
    f32             windFrequency = 1.0f;
    f32             windStiffness = 0.35f;
    f32             windGustStrength = 0.20f;
    bool            foliageGradientEnabled = false;
    Vec3            foliageRootColor = Vec3(0.20f, 0.25f, 0.05f);
    Vec3            foliageTipColor = Vec3(0.55f, 0.65f, 0.12f);
    f32             foliageGradientStrength = 1.0f;
    f32             foliageAlbedoInfluence = 1.0f;
    bool            debugDisableWind = false;
    bool            debugForceSimpleWind = false;

    bool            grassRenderEnabled = false;
    u32             grassShaderAssetHigh = 0u;
    u32             grassShaderAssetLow = 0u;
    u32             grassFloatCount = 0u;
    f32             grassFloatValues[BindlessMeshDrawDesc::kMaxGrassFloatParameters] = {};
    u32             grassVectorCount = 0u;
    Vec4            grassVectorValues[BindlessMeshDrawDesc::kMaxGrassVectorParameters] = {};
    u32             grassTextureCount = 0u;
    u32             grassTextureIndices[BindlessMeshDrawDesc::kMaxGrassTextureParameters] = {};

    Span<const Mat4x4> instances{};

    u32             indexCount = 0;
    u32             firstIndex = 0;
    i32             vertexOffset = 0;
    bool            castShadows = false;
};

enum class RendererPresentMode : u8
{
    Unknown = 0,
    Fifo,
    Mailbox,
    Immediate,
    FifoRelaxed,
};

/// @brief Runtime renderer frame pacing statistics.
/// @details These values reflect renderer submission/presentation behavior,
///          not just app loop tick rate.
struct RendererFrameStats
{
    f32 presentedFps = 0.0f;             ///< Short-window FPS based on successful presents.
    f32 averagePresentedFps = 0.0f;      ///< Average FPS since renderer initialization.
    f32 presentIntervalAvgMs = 0.0f;     ///< Average present-to-present interval over recent frames.
    f32 presentIntervalP95Ms = 0.0f;     ///< 95th percentile present interval over recent frames.
    f32 presentIntervalP99Ms = 0.0f;     ///< 99th percentile present interval over recent frames.
    f32 presentJitterMs = 0.0f;          ///< Std-dev of recent present intervals.
    f32 skippedBeginFramePercent = 0.0f; ///< Percentage of BeginFrame calls skipped.
    u64 beginFrameAttempts = 0;          ///< Total BeginFrame calls.
    u64 beginFrameAccepted = 0;          ///< BeginFrame calls that proceeded.
    u64 presentedFrames = 0;             ///< Total successful presents.
    bool vsyncEnabled = true;            ///< Current VSync preference on swapchain.
    RendererPresentMode presentMode = RendererPresentMode::Unknown; ///< Active swapchain present mode.
    f32 activeOutputRefreshHz = 0.0f;    ///< Active output refresh detected by platform monitor query.
    u64 activeOutputId = 0;              ///< Platform monitor identity (0 when unavailable).
};

struct BindlessMeshStats
{
    u32 totalSubmittedMeshItems = 0u;
    u32 staticMeshItems = 0u;
    u32 terrainItems = 0u;
    u32 foliageItems = 0u;
    u32 grassItems = 0u;

    u32 drawCalls = 0u;
    u32 pipelineBindCount = 0u;
    u32 vertexIndexBufferBindCount = 0u;

    f32 sortTimeMs = 0.0f;
    f32 materialLookupTimeMs = 0.0f;
    f32 descriptorLookupTimeMs = 0.0f;
};

struct ProceduralGrassGpuDebugStats
{
    u32 gpuBatchCount = 0u;
    u32 candidateRenderChunkCount = 0u;
    u32 candidateCount = 0u;
    u32 acceptedInstanceCount = 0u;
    u32 generatedInstanceCount = 0u;
    u32 droppedInstanceCount = 0u;
    std::vector<u32> droppedInstancesPerChunk{};
    u32 maxInstanceCapacity = 0u;
    u32 totalReservedInstanceBudget = 0u;
    u32 activeIndirectDrawCount = 0u;
    u32 indirectInstanceCount = 0u;
    u32 bufferOverflowFlag = 0u;
    u32 counterOverflowFlag = 0u;
    u32 rejectOutOfBoundsCount = 0u;
    u32 rejectInclusionCount = 0u;
    u32 rejectExclusionCount = 0u;
    u32 rejectLayerCount = 0u;
    u32 rejectPatchCount = 0u;
    u32 rejectHeightCount = 0u;
    u32 rejectSlopeCount = 0u;
    u32 rejectDensityCount = 0u;
    u32 computeDispatchCount = 0u;
    f32 jitterStrengthGpu = 0.0f;
    f32 cellRandomOffsetStrengthGpu = 0.0f;
    f32 cellRotationRangeGpu = 0.0f;
    u32 windEnabledGpu = 0u;
    f32 windAmplitudeGpu = 0.0f;
    f32 windFrequencyGpu = 0.0f;
    f32 windStiffnessGpu = 0.0f;
    f32 windGustStrengthGpu = 0.0f;
};

struct RendererFrameDiagnostics
{
    u32 commandBuffersSubmitted = 0u;
    u32 renderQueuesSubmitted = 0u;
    u32 drawCallsSubmitted = 0u;
    u32 descriptorSetsAllocated = 0u;
    u32 descriptorSetsUpdated = 0u;
    u32 buffersCreated = 0u;
    u32 buffersDestroyed = 0u;
    u32 texturesCreated = 0u;
    u32 texturesDestroyed = 0u;
    u32 stagingUploads = 0u;
    u32 deletionQueueSize = 0u;
    u32 framesInFlight = 0u;

    f32 frameFenceWaitTimeMs = 0.0f;
    f32 acquireImageTimeMs = 0.0f;
    f32 presentTimeMs = 0.0f;
    f32 gpuFrameTimeMs = 0.0f;
    f32 cpuFrameTimeMs = 0.0f;
};

struct RTShadowFeatureToggles
{
    bool enableVisibility = true;
    bool enableTemporalAccumulation = false;
    bool enableSpatialFilter = false;
    bool enableIntensityRemap = false;
    bool enableLightDistanceCulling = true;
    bool enableBackfaceCulling = true;
    bool enableScreenSpaceLightCulling = false;
    bool enableShadowDistanceCulling = true;
    bool enableLightShadowFlags = true;
    bool enableSmallObjectLightCulling = false;
    bool enableShadowLod = false;
    bool enableSkipRaysFullyLit = false;
};

/// @brief CPU-side point light payload submitted to the renderer.
struct PointLightData
{
    Vec3 position = Vec3::Zero();
    Vec3 color = Vec3::One();
    f32  intensity = 1.0f;
    f32  radius = 10.0f;
};

/// @brief CPU-side spot light payload submitted to the renderer.
struct SpotLightData
{
    Vec3 position = Vec3::Zero();
    Vec3 direction = Vec3(0.0f, -1.0f, 0.0f);
    Vec3 color = Vec3::One();
    f32  intensity = 1.0f;
    f32  range = 20.0f;
    f32  innerAngle = 0.3490f;
    f32  outerAngle = 0.5236f;
};

enum class SkylightSourceType : u32
{
    CaptureScene = 0,
    SpecifiedCubemap = 1,
};

/// @brief CPU-side skylight payload submitted to the renderer.
struct SkylightData
{
    static constexpr u32 kInvalidTextureIndex = 0xFFFFFFFFu;

    SkylightSourceType sourceType = SkylightSourceType::CaptureScene;
    bool realTimeRecapture = true;
    u32 captureRevision = 0;
    u32 cubemapTextureIndices[6] =
    {
        kInvalidTextureIndex,
        kInvalidTextureIndex,
        kInvalidTextureIndex,
        kInvalidTextureIndex,
        kInvalidTextureIndex,
        kInvalidTextureIndex,
    };

    Vec3 color = Vec3::One();
    f32  intensity = 0.15f;
};

enum class SkyboxMode : u32
{
    Gradient = 0,
    Cubemap = 1,
};

/// @brief CPU-side skybox payload submitted to the renderer.
struct SkyboxData
{
    static constexpr u32 kInvalidTextureIndex = 0xFFFFFFFFu;
    bool enabled = true;

    SkyboxMode mode = SkyboxMode::Gradient;

    Vec3 gradientTopColor = Vec3(0.17f, 0.36f, 0.82f);
    Vec3 gradientHorizonColor = Vec3(0.68f, 0.78f, 0.93f);
    Vec3 gradientBottomColor = Vec3(0.93f, 0.96f, 0.99f);
    f32  gradientExponent = 1.0f;

    u32 cubemapTextureIndices[6] =
    {
        kInvalidTextureIndex,
        kInvalidTextureIndex,
        kInvalidTextureIndex,
        kInvalidTextureIndex,
        kInvalidTextureIndex,
        kInvalidTextureIndex,
    };
    Vec3 cubemapTint = Vec3::One();
    f32  cubemapExposure = 1.0f;

    Vec3 ambientColor = Vec3(0.70f, 0.78f, 0.90f);
    f32  ambientIntensity = 0.18f;
};

/// @brief CPU-side post-processing controls submitted to the renderer.
struct PostProcessStageSettings
{
    AntiAliasingMode antiAliasingMode = AntiAliasingMode::None;
    f32 fxaaEdgeThreshold = 0.10f;
    f32 fxaaSubpixelBlend = 0.55f;
    f32 taaBaseBlend = 0.16f;
    f32 taaMotionBlend = 0.55f;
    f32 taaDepthRejection = 0.002f;
    f32 taaSharpness = 0.22f;
    f32 smaaEdgeThreshold = 0.08f;
    f32 smaaMaxSearchSteps = 24.0f;
    f32 smaaCornerRounding = 12.0f;

    bool enableFog = false;
    Vec3 fogColor = Vec3(0.5f, 0.6f, 0.7f);
    f32  fogDensity = 0.02f;

    bool enableExposure = false;
    bool autoExposure = false; // false = manual, true = auto.
    f32  exposure = 1.0f;

    bool enableToneMapping = false;

    bool enableBloom = false;
    f32  bloomThreshold = 1.0f;
    f32  bloomIntensity = 0.8f;

    bool enableGammaCorrection = false;
    f32  gamma = 2.2f;

    bool enableColorGrading = false;
    f32  saturation = 1.0f;
};

/// @brief Top-level renderer — manages the entire GPU rendering pipeline.
///
/// Usage:
///   1. Initialize(desc) — creates device, swapchain, sync, commands, memory.
///   2. Each frame: BeginFrame() → record draws → EndFrame().
///   3. Shutdown() — destroys everything in reverse order.
///
/// The Renderer owns all Vulkan subsystems. External code only interacts
/// through this public API and opaque RHI handles.
class Renderer
{
public:
    static constexpr u32 kInvalidBonePaletteOffset = 0xFFFFFFFFu;

    Renderer() = default;
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    /// @brief Initializes the entire rendering backend.
    /// @param desc Configuration including window handle and framebuffer size.
    /// @return true on success, false on failure (logged).
    [[nodiscard]] bool Initialize(const RendererDesc& desc);

    /// @brief Shuts down the rendering backend in reverse init order.
    void Shutdown();

    /// @brief Begins a new frame — acquires swapchain image, resets commands.
    /// @return true if frame is valid (false if swapchain needs recreate and window is minimized).
    [[nodiscard]] bool BeginFrame();

    /// @brief Ends the current frame — submits commands, presents.
    void EndFrame();

    /// @brief Notifies the renderer that the window was resized.
    /// @param width New framebuffer width.
    /// @param height New framebuffer height.
    void OnResize(u32 width, u32 height);

    /// @brief Returns true if the renderer is initialized and ready.
    [[nodiscard]] bool IsInitialized() const { return m_isInitialized; }

    /// @brief Returns renderer-side frame pacing statistics.
    [[nodiscard]] RendererFrameStats GetFrameStats() const;

    /// @brief Enables/disables VSync (swapchain present mode preference).
    void SetVSyncEnabled(bool enabled);

    /// @brief Returns whether VSync is currently enabled.
    [[nodiscard]] bool IsVSyncEnabled() const;

    /// @brief Returns the number of main-scene graphics draw commands recorded in the previous frame.
    [[nodiscard]] u32 GetLastFrameDrawCallCount() const;

    /// @brief Returns total scene batch groups recorded in the previous frame.
    [[nodiscard]] u32 GetLastFrameBatchCount() const;

    /// @brief Returns the logical main-scene draws executed in the previous frame.
    /// For indirect multi-draw, this is the sum of drawCount across recorded commands.
    [[nodiscard]] u32 GetLastFrameLogicalDrawCount() const;

    /// @brief Returns the number of submitted scene items before batching in the previous frame.
    [[nodiscard]] u32 GetLastFrameSceneItemCount() const;

    /// @brief Returns static-batch count recorded in the previous frame.
    [[nodiscard]] u32 GetLastFrameStaticBatchCount() const;

    /// @brief Returns dynamic-batch count recorded in the previous frame.
    [[nodiscard]] u32 GetLastFrameDynamicBatchCount() const;

    /// @brief Returns previous-frame bindless scene draw stats.
    [[nodiscard]] BindlessMeshStats GetLastFrameBindlessMeshStats() const;

    /// @brief Returns previous-frame procedural grass GPU compute counters.
    [[nodiscard]] ProceduralGrassGpuDebugStats GetLastFrameProceduralGrassGpuDebugStats() const;

    /// @brief Returns previous-frame renderer diagnostics used for stall analysis.
    [[nodiscard]] RendererFrameDiagnostics GetLastFrameDiagnostics() const;

    /// @brief Returns the current frame index (0 to kMaxFramesInFlight-1).
    [[nodiscard]] u32 CurrentFrame() const { return m_currentFrame; }

    // ── Draw Commands (Phase 7) ────────────────────────────────────────────

    /// @brief Draws the built-in hardcoded triangle. Call between BeginFrame/EndFrame.
    void DrawTriangle();

    // ── Draw Commands (Phase 8: Bindless) ────────────────────────────────────

    /// @brief Draws the built-in bindless textured quad (Phase 8 demo).
    ///
    /// Submits a draw with the bindless descriptor system bound.
    /// The quad uses transform index 0 and material index 0 from the
    /// pre-populated SSBO data. Call between BeginFrame/EndFrame.
    void DrawBindlessQuad();

    /// @brief Ensures a bindless scene mesh is resident in the scene mesh cache.
    /// @details Use this before draw submission to separate first-use upload work from draw flush.
    ///          Call between BeginFrame/EndFrame.
    [[nodiscard]] bool EnsureBindlessMeshResident(const BindlessMeshResidentDesc& mesh);

    /// @brief Invalidates a resident bindless scene mesh so changed CPU mesh bytes are uploaded again.
    void InvalidateBindlessMeshResident(u64 meshKey);

    /// @brief Queues a bindless scene mesh draw for the current frame.
    /// @details Ensures mesh residency and appends one draw item.
    ///          Call between BeginFrame/EndFrame.
    void SubmitBindlessMeshDraw(const BindlessMeshDrawDesc& draw);

    /// @brief Queues a terrain draw for the current frame using the dedicated terrain pipeline.
    /// @details Uses the same draw payload ABI as bindless mesh draws, but routes render-time
    ///          pipeline selection through terrain-specific shaders.
    void SubmitBindlessTerrainDraw(const BindlessMeshDrawDesc& draw);

    /// @brief Queues a foliage draw for the current frame in the dedicated foliage queue.
    void SubmitBindlessFoliageDraw(const BindlessMeshDrawDesc& draw);

    /// @brief Queues a grass draw for the current frame in the dedicated grass queue.
    void SubmitBindlessGrassDraw(const BindlessMeshDrawDesc& draw);

    /// @brief Queues a batched grass draw for the current frame.
    /// @details One submitted batch represents many grass instances sharing mesh/material/shader state.
    void SubmitGrassBatch(const GrassRenderBatchDesc& batch);

    /// @brief Queues GPU-generated procedural grass (compute generation + indirect rendering).
    void SubmitProceduralGrassGpuBatch(const ProceduralGrassGpuBatchDesc& batch);

    /// @brief Queues one HISM foliage leaf draw for the current frame.
    /// @details Renderer-owned cluster buffers are only re-uploaded when `uploadRevision` changes.
    void SubmitFoliageHismDraw(const FoliageHismDrawDesc& draw);

    /// @brief Uploads one contiguous bone palette into the current frame skinning SSBO.
    /// @return Palette start offset, or kInvalidBonePaletteOffset on overflow/failure.
    [[nodiscard]] u32 UploadBoneMatrices(Span<const Mat4x4> boneMatrices);

    /// @brief Emits a single bindless scene pass for queued mesh draws.
    /// @details No-op when nothing has been submitted this frame.
    void DrawSubmittedBindlessMeshes();

    /// @brief Prepares/submits queued foliage batches before the main bindless draw flush.
    void DrawSubmittedFoliageBatches();

    /// @brief Prepares/submits queued grass batches before the main bindless draw flush.
    void DrawSubmittedGrassBatches();

    /// @brief Registers an RGBA8 texture in the bindless texture array.
    /// @param rgbaPixels RGBA8 pixel data (width*height*4 bytes).
    /// @param width      Texture width in pixels.
    /// @param height     Texture height in pixels.
    /// @param outTextureIndex Receives bindless texture slot on success.
    /// @param useSrgbFormat True to create SRGB texture (default), false for UNORM.
    /// @return true if uploaded and registered, false otherwise.
    [[nodiscard]] bool RegisterRuntimeTextureRgba8(Span<const u8> rgbaPixels,
                                                   u32 width,
                                                   u32 height,
                                                   u32& outTextureIndex,
                                                   bool useSrgbFormat = true);

    /// @brief Updates pixel contents for an existing runtime RGBA8 texture slot.
    /// @details Reuses the existing bindless texture index; the slot must come from RegisterRuntimeTextureRgba8* APIs.
    /// @param textureIndex Existing runtime bindless texture slot.
    /// @param rgbaPixels   RGBA8 pixel data (width*height*4 bytes).
    /// @param width        Texture width in pixels.
    /// @param height       Texture height in pixels.
    /// @return true if the texture payload was updated, false otherwise.
    [[nodiscard]] bool UpdateRuntimeTextureRgba8(u32 textureIndex,
                                                 Span<const u8> rgbaPixels,
                                                 u32 width,
                                                 u32 height);

    /// @brief Updates a sub-rectangle for an existing runtime RGBA8 texture slot.
    /// @details Reuses the existing bindless texture index; the slot must come from RegisterRuntimeTextureRgba8* APIs.
    /// @param textureIndex Existing runtime bindless texture slot.
    /// @param rgbaPixels   RGBA8 pixel data (width*height*4 bytes) for the region.
    /// @param x            Destination X offset in pixels.
    /// @param y            Destination Y offset in pixels.
    /// @param width        Region width in pixels.
    /// @param height       Region height in pixels.
    /// @return true if the texture region payload was updated, false otherwise.
    [[nodiscard]] bool UpdateRuntimeTextureRegionRgba8(u32 textureIndex,
                                                       Span<const u8> rgbaPixels,
                                                       u32 x,
                                                       u32 y,
                                                       u32 width,
                                                       u32 height);

    /// @brief Registers a single-channel R16_SNORM texture in the bindless texture array.
    /// @param snormPixels R16_SNORM pixel data (width*height elements).
    /// @param width       Texture width in pixels.
    /// @param height      Texture height in pixels.
    /// @param outTextureIndex Receives bindless texture slot on success.
    /// @return true if uploaded and registered, false otherwise.
    [[nodiscard]] bool RegisterRuntimeTextureR16Snorm(Span<const i16> snormPixels,
                                                      u32 width,
                                                      u32 height,
                                                      u32& outTextureIndex);

    /// @brief Updates pixel contents for an existing runtime R16_SNORM texture slot.
    /// @details Reuses the existing bindless texture index; the slot must come from RegisterRuntimeTextureR16Snorm.
    /// @param textureIndex Existing runtime bindless texture slot.
    /// @param snormPixels  R16_SNORM pixel data (width*height elements).
    /// @param width        Texture width in pixels.
    /// @param height       Texture height in pixels.
    /// @return true if the texture payload was updated, false otherwise.
    [[nodiscard]] bool UpdateRuntimeTextureR16Snorm(u32 textureIndex,
                                                    Span<const i16> snormPixels,
                                                    u32 width,
                                                    u32 height);

    /// @brief Updates a sub-rectangle for an existing runtime R16_SNORM texture slot.
    /// @details Reuses the existing bindless texture index; the slot must come from RegisterRuntimeTextureR16Snorm.
    /// @param textureIndex Existing runtime bindless texture slot.
    /// @param snormPixels  R16_SNORM pixel data (width*height elements) for the region.
    /// @param x            Destination X offset in pixels.
    /// @param y            Destination Y offset in pixels.
    /// @param width        Region width in pixels.
    /// @param height       Region height in pixels.
    /// @return true if the texture region payload was updated, false otherwise.
    [[nodiscard]] bool UpdateRuntimeTextureRegionR16Snorm(u32 textureIndex,
                                                          Span<const i16> snormPixels,
                                                          u32 x,
                                                          u32 y,
                                                          u32 width,
                                                          u32 height);

    /// @brief Registers an RGBA8 texture and creates an ImGui texture ID for overlay usage.
    /// @details Requires initialized ImGui backend and editor viewport sampler.
    /// @param rgbaPixels RGBA8 pixel data (width*height*4 bytes).
    /// @param width      Texture width in pixels.
    /// @param height     Texture height in pixels.
    /// @param outTextureIndex Receives bindless texture slot on success.
    /// @param outImGuiTextureId Receives ImGui texture ID suitable for ImGui::Image/AddImage.
    /// @param useSrgbFormat True to create SRGB texture (default), false for UNORM.
    /// @return true if uploaded and ImGui texture id created, false otherwise.
    [[nodiscard]] bool RegisterRuntimeTextureRgba8ImGui(Span<const u8> rgbaPixels,
                                                        u32 width,
                                                        u32 height,
                                                        u32& outTextureIndex,
                                                        void*& outImGuiTextureId,
                                                        bool useSrgbFormat = true);

    /// @brief Returns (or lazily creates) an ImGui texture ID for a runtime bindless texture slot.
    /// @details The slot must have been created through RegisterRuntimeTextureRgba8* APIs.
    /// @param textureIndex Runtime bindless texture slot.
    /// @param outImGuiTextureId Receives ImGui texture ID suitable for ImGui::Image/AddImage.
    /// @return true if a matching runtime texture exists and an ImGui texture ID is available.
    [[nodiscard]] bool TryGetRuntimeTextureImGuiId(u32 textureIndex,
                                                   void*& outImGuiTextureId);

    // ── Camera Integration (Phase 11.5d) ────────────────────────────────────

    /// @brief Sets the view-projection matrix for the current frame.
    /// @param viewProj Combined view * projection matrix.
    void SetViewProjection(const Mat4x4& viewProj);

    /// @brief Sets the camera matrices for shadow cascade computation.
    /// @param view    Camera view matrix.
    /// @param proj    Camera projection matrix.
    /// @param nearZ   Camera near plane distance.
    /// @param farZ    Camera far plane distance.
    /// @param position Camera world position.
    void SetCameraData(const Mat4x4& view, const Mat4x4& proj,
                       f32 nearZ, f32 farZ, const Vec3& position);

    // ── Lighting & Shadows (Phase 15) ────────────────────────────────────────

    /// @brief Sets directional light parameters for the current frame.
    /// @param direction   Normalized light direction (world space, toward light).
    /// @param color       Light color (linear RGB).
    /// @param intensity   Light intensity multiplier.
    /// @param castShadows Whether this light casts shadows.
    /// @param shadowBias  Depth bias for shadow acne prevention.
    /// @param normalBias  Normal-based bias for shadow acne prevention.
    /// @param cascadeLambda PSSM cascade split factor (0=uniform, 1=logarithmic).
    /// @param shadowDistance Maximum shadow distance from camera.
    /// @param rtShadowMaxDistanceOverride RT shadow cap override (<=0 uses capability default cap).
    /// @param dynamicShadowDistanceScaling Enables adaptive RT shadow distance scaling under load.
    void SetDirectionalLight(const Vec3& direction, const Vec3& color,
                             f32 intensity, bool castShadows,
                             f32 shadowBias, f32 normalBias,
                             f32 cascadeLambda, f32 shadowDistance,
                             f32 rtShadowMaxDistanceOverride,
                             bool dynamicShadowDistanceScaling);

    /// @brief Sets local point lights for the current frame.
    /// @details Renderer applies an internal fixed upper bound for predictable cost.
    void SetPointLights(Span<const PointLightData> lights);

    /// @brief Sets local spot lights for the current frame.
    /// @details Renderer applies an internal fixed upper bound for predictable cost.
    void SetSpotLights(Span<const SpotLightData> lights);

    /// @brief Sets skylight ambient contribution for the current frame.
    void SetSkylight(const SkylightData& skylight);

    /// @brief Sets skybox background parameters for the current frame.
    void SetSkybox(const SkyboxData& skybox);

    /// @brief Sets SSAO post-process controls for the current frame.
    /// @details SSAO is evaluated in the offscreen viewport path using a
    ///          half-resolution gather + blur pipeline.
    void SetSSAO(bool enabled, f32 radius, f32 bias, f32 intensity = 1.0f);

    /// @brief Sets post-processing stage controls for the current frame.
    /// @details SSAO, fog, exposure (manual/auto), tone mapping, gamma, and
    ///          color grading saturation are implemented.
    void SetPostProcessSettings(const PostProcessStageSettings& settings);

    /// @brief Sets scene-global wind simulation parameters.
    void SetWindSettings(const WindSettings& settings);

    // ── Shadow Mode (Phase 15-RT) ───────────────────────────────────────────

    /// @brief Sets the active shadow rendering mode.
    /// @details Defaults to ShadowMode::RayTraced.  CSMDebug is intended for
    ///          development/debug only and is never used in production.
    /// @param mode The desired shadow mode.
    void SetShadowMode(ShadowMode mode);

    /// @brief Returns the currently active shadow mode.
    [[nodiscard]] ShadowMode GetShadowMode() const;

    /// @brief Returns true when ray-traced shadows are active (the default).
    [[nodiscard]] bool IsRTShadowActive() const;

    /// @brief Enables/disables individual RT shadow features for diagnosis.
    void SetRTShadowFeatureToggles(const RTShadowFeatureToggles& toggles);

    /// @brief Returns the current RT shadow feature toggles.
    [[nodiscard]] RTShadowFeatureToggles GetRTShadowFeatureToggles() const;

    // ── GPU Resource API (Phase 7+) ─────────────────────────────────────────

    /// @brief Creates a GPU buffer.
    [[nodiscard]] GPUBufferHandle CreateBuffer(
        usize size,
        BufferUsage usage,
        MemoryLocation location);

    /// @brief Destroys a GPU buffer.
    void DestroyBuffer(GPUBufferHandle handle);

    // ── ImGui Integration (Phase 11.7) ──────────────────────────────────────

    /// @brief Initializes the ImGui Vulkan/GLFW backend.
    /// @details Must be called after Initialize(). Sets up the ImGui descriptor pool,
    ///          Vulkan backend, and GLFW input backend.
    /// @return true on success.
    [[nodiscard]] bool InitializeImGui();

    /// @brief Shuts down the ImGui backends, must be called before Shutdown().
    void ShutdownImGui();

    /// @brief Begins a new ImGui frame. Call once per frame before any ImGui:: calls.
    void ImGuiNewFrame();

    /// @brief Renders ImGui draw data via a frame graph pass.
    /// @details Call after all ImGui::Render() calls. Adds a frame graph pass
    ///          that draws ImGui's rendered data to the backbuffer.
    void ImGuiRenderPass();

    // ── Offscreen Viewport (Phase 16.5) ─────────────────────────────────────

    /// @brief Creates an offscreen render target for the editor viewport.
    /// @param width  Viewport width in pixels.
    /// @param height Viewport height in pixels.
    /// @return true on success.
    [[nodiscard]] bool InitializeOffscreenViewport(u32 width, u32 height);

    /// @brief Destroys the offscreen viewport resources.
    void ShutdownOffscreenViewport();

    /// @brief Resizes the offscreen viewport render target.
    /// @param width  New width in pixels.
    /// @param height New height in pixels.
    void ResizeOffscreenViewport(u32 width, u32 height);

    /// @brief Returns the ImGui texture ID for the viewport render target.
    /// @return Opaque texture ID suitable for ImGui::Image(), or nullptr.
    [[nodiscard]] void* GetViewportTextureId() const;

    /// @brief Returns the ImGui texture ID for an editor selection debug view.
    [[nodiscard]] void* GetViewportTextureId(EditorSelectionDebugView debugView) const;

    /// @brief Returns the ImGui texture ID for a specific offscreen viewport debug buffer.
    [[nodiscard]] void* GetViewportTextureId(EditorViewportDebugView debugView) const;

    /// @brief Returns true when a specific offscreen viewport debug buffer is currently available.
    [[nodiscard]] bool IsViewportDebugViewAvailable(EditorViewportDebugView debugView) const;

    /// @brief Returns the current offscreen viewport width.
    [[nodiscard]] u32 GetViewportWidth() const;

    /// @brief Returns the current offscreen viewport height.
    [[nodiscard]] u32 GetViewportHeight() const;

    /// @brief Returns true if the offscreen viewport is active.
    [[nodiscard]] bool IsOffscreenViewportEnabled() const;

    /// @brief Uploads the reusable unit wire cube mesh used by editor bounds visualization.
    [[nodiscard]] bool InitializeEditorWireCubeMesh(const EditorWireCubeMeshDesc& mesh);

    /// @brief Uploads or replaces one reusable unit wire primitive mesh used by editor overlays.
    [[nodiscard]] bool InitializeEditorWireMesh(EditorWirePrimitive primitive, const EditorWireMeshDesc& mesh);

    /// @brief Queues one editor bounds box draw for the current frame.
    void SubmitEditorBoundsDraw(const EditorBoundsDrawDesc& draw);

    /// @brief Queues one editor wire primitive draw for the current frame.
    void SubmitEditorWireDraw(const EditorWireDrawDesc& draw);

    /// @brief Enables or configures editor-only selection rendering passes.
    void SetEditorSelectionRenderConfig(const EditorSelectionRenderConfig& config);

    /// @brief Queues an editor selection pick for the current viewport frame.
    void RequestViewportSelectionPick(u32 viewportPixelX, u32 viewportPixelY);

    /// @brief Consumes the latest completed editor selection pick result.
    [[nodiscard]] bool ConsumeViewportSelectionPickResult(u32& outSelectionObjectId);

private:
    [[nodiscard]] bool EnsureBindlessStridePipeline(u32 vertexStride);
    [[nodiscard]] bool EnsureTerrainStridePipeline(u32 vertexStride);
    [[nodiscard]] bool EnsureBindlessRefractionStridePipeline(u32 vertexStride);
    [[nodiscard]] bool EnsureBindlessTransparentStridePipeline(u32 vertexStride);
    [[nodiscard]] bool EnsureGBufferStridePipeline(u32 vertexStride);
    [[nodiscard]] bool EnsureShadowStridePipeline(u32 vertexStride);
    [[nodiscard]] bool EnsureSelectionIdStridePipeline(u32 vertexStride);
    [[nodiscard]] bool EnsureSelectionMaskStridePipeline(u32 vertexStride);

    /// @brief Creates the hardcoded triangle vertex buffer and pipeline.
    bool SetupTriangle();

    /// @brief Destroys the triangle resources.
    void TeardownTriangle();

    /// @brief Creates the bindless textured quad resources for Phase 8 demo.
    bool SetupBindlessDemo();

    /// @brief Destroys all bindless demo resources.
    void TeardownBindlessDemo();

    /// @brief Creates shadow map atlas, shadow pipeline, and shadow sampler.
    bool SetupShadowMapping();

    /// @brief Destroys shadow mapping resources.
    void TeardownShadowMapping();

    /// @brief Initializes RT shadow subsystems (capability probe, accel structures, pipeline, denoiser).
    void SetupRTShadows();

    /// @brief Destroys all RT shadow resources.
    void TeardownRTShadows();

    /// @brief Records the shadow depth pass on the current command buffer.
    void RecordShadowPass();

    /// @brief Computes CSM cascade split distances and view-projection matrices.
    void ComputeCascadeData();

    struct Impl;
    Impl* m_impl          = nullptr;
    bool  m_isInitialized = false;
    u32   m_currentFrame  = 0;
    u32   m_width         = 0;
    u32   m_height        = 0;
    bool  m_framebufferResized = false;
};

} // namespace Genesis::Render
