/// @file Renderer.cpp
/// @brief Public renderer implementation — Vulkan backend.

#include <Genesis/Renderer/Renderer.h>
#include <Genesis/Renderer/FrameGraph.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Log/Log.h>
#include <Genesis/Core/Math/Vec3.h>
#include "../../../Runtime/Include/Genesis/Runtime/Profiling/CPUTimer.h"
#include "../../../Runtime/Include/Genesis/Runtime/Profiling/GPUTimer.h"
#include "../../../Runtime/Include/Genesis/Runtime/Profiling/ProfilerManager.h"

#include "VulkanDevice.h"
#include "VulkanSwapchain.h"
#include "VulkanSync.h"
#include "VulkanCommands.h"
#include "VulkanMemory.h"
#include "VulkanShader.h"
#include "VulkanPipeline.h"
#include "VulkanBindless.h"
#include "VulkanRTCapability.h"
#include "VulkanAccelStructure.h"
#include "VulkanRTShadows.h"
#include "VulkanShadowDenoiser.h"

#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>
#include <Genesis/Renderer/ImGuiStyle.h>

#include <tracy/Tracy.hpp>
#include <tracy/TracyVulkan.hpp>

#include <GLFW/glfw3.h>
#if defined(GEN_PLATFORM_WINDOWS)
    #define GLFW_EXPOSE_NATIVE_WIN32
    #include <GLFW/glfw3native.h>
#endif

#include <cmath>
#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstring>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <thread>
#include <unordered_map>

namespace Genesis::Render
{

namespace
{
static constexpr u32 kMaxCachedSceneMeshes = 256;
static constexpr u32 kMaxSceneDrawsPerFrame = 4096;
static constexpr u32 kMaxEditorBoundsDraws = 2048;
static constexpr u32 kEditorWirePrimitiveCount = static_cast<u32>(EditorWirePrimitive::TerrainBrush) + 1u;
static constexpr u32 kBindlessVertexStride = 48;
static constexpr u32 kSkinnedVertexStride = 80;
static constexpr u32 kMaxStridePipelineVariants = 16;
static constexpr u32 kMaxBoneMatricesPerFrame = kMaxBoneMatrices;
static constexpr u32 kMaxRuntimeTextures = 512;
static constexpr bool kEnableSubmeshDebugLogs = false;
static constexpr u32 kRTHeavySceneDrawThreshold = 80;
static constexpr f32 kRTHeavySceneShadowDistanceScale = 0.75f;
static constexpr f32 kRTRayShadowStressEnableMs = 6.5f;
static constexpr f32 kRTRayShadowStressDisableMs = 4.5f;
static constexpr f32 kRTStressShadowDistanceScale = 0.55f;
static constexpr f32 kRTShadowHistoryResetMotion = 0.015f;
static constexpr f32 kTaaJitterScale = 0.35f;
static constexpr VkFormat kSceneHdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
static constexpr VkFormat kDisplayLdrFormat = VK_FORMAT_B8G8R8A8_UNORM;

struct MonitorRefreshInfo
{
    GLFWmonitor* monitor = nullptr;
    f32          refreshHz = 0.0f;
    std::uintptr_t nativeMonitorId = 0;
};

[[nodiscard]] u32 ToWirePrimitiveIndex(EditorWirePrimitive primitive)
{
    switch (primitive)
    {
        case EditorWirePrimitive::Cube: return 0;
        case EditorWirePrimitive::Sphere: return 1;
        case EditorWirePrimitive::Capsule: return 2;
        case EditorWirePrimitive::Cylinder: return 3;
        case EditorWirePrimitive::Cone: return 4;
        case EditorWirePrimitive::Hemisphere: return 5;
        case EditorWirePrimitive::Grid: return 6;
        case EditorWirePrimitive::TerrainBrush: return 7;
        default: return 0;
    }
}

[[nodiscard]] u32 PackFixed01ToU16(f32 v)
{
    const f32 clamped = std::clamp(v, 0.0f, 1.0f);
    return static_cast<u32>(clamped * 10000.0f + 0.5f) & 0xFFFFu;
}

[[nodiscard]] u32 PackFxaaParams(f32 edgeThreshold, f32 subpixelBlend)
{
    const u32 edgePacked = PackFixed01ToU16(edgeThreshold);
    const u32 subpixelPacked = PackFixed01ToU16(subpixelBlend);
    return edgePacked | (subpixelPacked << 16u);
}

[[nodiscard]] u32 PackSmaaEdgeParams(f32 edgeThreshold)
{
    return PackFixed01ToU16(edgeThreshold);
}

[[nodiscard]] u32 PackSmaaBlendParams(f32 maxSearchSteps, f32 cornerRounding)
{
    const u32 steps = static_cast<u32>(std::clamp(maxSearchSteps, 1.0f, 64.0f) + 0.5f) & 0xFFFFu;
    const u32 corner = static_cast<u32>(std::clamp(cornerRounding, 0.0f, 100.0f) * 100.0f + 0.5f) & 0xFFFFu;
    return steps | (corner << 16u);
}

[[nodiscard]] u32 PackTaaBlendParams(f32 baseBlend, f32 motionBlend)
{
    const u32 basePacked = PackFixed01ToU16(baseBlend);
    const u32 motionPacked = PackFixed01ToU16(motionBlend);
    return basePacked | (motionPacked << 16u);
}

[[nodiscard]] u32 PackTaaStabilityParams(f32 depthReject, f32 sharpness)
{
    const u32 depthPacked = static_cast<u32>(std::clamp(depthReject, 0.0f, 0.06f) * 1000000.0f + 0.5f) & 0xFFFFu;
    const u32 sharpPacked = PackFixed01ToU16(sharpness);
    return depthPacked | (sharpPacked << 16u);
}

[[nodiscard]] u32 PackFloatBits(f32 value)
{
    return std::bit_cast<u32>(value);
}

[[nodiscard]] u32 HashU32(u32 x)
{
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x;
}

[[nodiscard]] u64 HashU64(u64 x)
{
    x ^= x >> 30;
    x *= 0xBF58476D1CE4E5B9ull;
    x ^= x >> 27;
    x *= 0x94D049BB133111EBull;
    x ^= x >> 31;
    return x;
}

inline void HashAppendBytes(u64& ioHash, const void* data, usize size)
{
    const auto* bytes = static_cast<const u8*>(data);
    for (usize i = 0; i < size; ++i)
    {
        ioHash ^= static_cast<u64>(bytes[i]);
        ioHash *= 1099511628211ull;
    }
}

template <typename T>
inline void HashAppendValue(u64& ioHash, const T& value)
{
    HashAppendBytes(ioHash, &value, sizeof(T));
}

[[nodiscard]] u64 BuildGrassCompatBatchKey(const GrassRenderBatchDesc& batch)
{
    u64 hash = 1469598103934665603ull;
    HashAppendValue(hash, batch.meshHandle);
    HashAppendValue(hash, batch.materialHandle);
    HashAppendValue(hash, batch.shaderHandle);
    HashAppendValue(hash, batch.meshKey);
    HashAppendValue(hash, batch.sharedIndexBufferKey);
    HashAppendValue(hash, batch.vertexStride);
    HashAppendValue(hash, batch.indexElementSize);
    HashAppendValue(hash, batch.indexCount);
    HashAppendValue(hash, batch.firstIndex);
    HashAppendValue(hash, batch.vertexOffset);
    HashAppendValue(hash, batch.castShadows);
    HashAppendValue(hash, batch.textureIndex);
    HashAppendValue(hash, batch.materialType);
    HashAppendValue(hash, batch.alphaType);
    HashAppendValue(hash, batch.roughness);
    HashAppendValue(hash, batch.specular);
    HashAppendValue(hash, batch.metallic);
    HashAppendValue(hash, batch.twoSided);
    HashAppendValue(hash, batch.alphaCutoff);
    HashAppendValue(hash, batch.uvType);
    HashAppendValue(hash, batch.uvTiling);
    HashAppendValue(hash, batch.uvOffset);
    HashAppendValue(hash, batch.uvScrollSpeed);
    HashAppendValue(hash, batch.uvRotationSpeed);
    HashAppendValue(hash, batch.emissiveColor);
    HashAppendValue(hash, batch.emissiveIntensity);
    HashAppendValue(hash, batch.emissiveTextureIndex);
    HashAppendValue(hash, batch.windEnabled);
    HashAppendValue(hash, batch.windDistributionType);
    HashAppendValue(hash, batch.windAmplitude);
    HashAppendValue(hash, batch.windFrequency);
    HashAppendValue(hash, batch.windStiffness);
    HashAppendValue(hash, batch.windGustStrength);
    HashAppendValue(hash, batch.foliageGradientEnabled);
    HashAppendValue(hash, batch.foliageRootColor);
    HashAppendValue(hash, batch.foliageTipColor);
    HashAppendValue(hash, batch.foliageGradientStrength);
    HashAppendValue(hash, batch.foliageAlbedoInfluence);
    HashAppendValue(hash, batch.grassShaderAssetHigh);
    HashAppendValue(hash, batch.grassShaderAssetLow);
    HashAppendValue(hash, batch.grassFloatCount);
    HashAppendBytes(hash, batch.grassFloatValues, sizeof(batch.grassFloatValues));
    HashAppendValue(hash, batch.grassVectorCount);
    HashAppendBytes(hash, batch.grassVectorValues, sizeof(batch.grassVectorValues));
    HashAppendValue(hash, batch.grassTextureCount);
    HashAppendBytes(hash, batch.grassTextureIndices, sizeof(batch.grassTextureIndices));
    return HashU64(hash);
}

[[nodiscard]] u64 BuildGrassInstanceRevision(Span<const Mat4x4> instances, u64 seed)
{
    u64 hash = 1469598103934665603ull;
    HashAppendValue(hash, seed);
    const u32 instanceCount = static_cast<u32>(instances.Size());
    HashAppendValue(hash, instanceCount);
    if (!instances.IsEmpty())
    {
        HashAppendBytes(
            hash,
            instances.Data(),
            sizeof(Mat4x4) * static_cast<usize>(instances.Size()));
    }
    return HashU64(hash);
}

[[nodiscard]] u64 BuildGrassResolvedStateRevision(const FoliageHismDrawDesc& draw, u32 meshCacheIndex)
{
    u64 hash = 1469598103934665603ull;
    HashAppendValue(hash, draw.meshHandle);
    HashAppendValue(hash, draw.materialHandle);
    HashAppendValue(hash, draw.shaderHandle);
    HashAppendValue(hash, meshCacheIndex);
    HashAppendValue(hash, draw.indexCount);
    HashAppendValue(hash, draw.firstIndex);
    HashAppendValue(hash, draw.vertexOffset);
    HashAppendValue(hash, draw.castShadows);
    HashAppendValue(hash, draw.textureIndex);
    HashAppendValue(hash, draw.baseColor);
    HashAppendValue(hash, draw.materialType);
    HashAppendValue(hash, draw.roughness);
    HashAppendValue(hash, draw.specular);
    HashAppendValue(hash, draw.metallic);
    HashAppendValue(hash, draw.twoSided);
    HashAppendValue(hash, draw.alphaType);
    HashAppendValue(hash, draw.alphaCutoff);
    HashAppendValue(hash, draw.uvType);
    HashAppendValue(hash, draw.uvTiling);
    HashAppendValue(hash, draw.uvOffset);
    HashAppendValue(hash, draw.uvScrollSpeed);
    HashAppendValue(hash, draw.uvRotationSpeed);
    HashAppendValue(hash, draw.emissiveColor);
    HashAppendValue(hash, draw.emissiveIntensity);
    HashAppendValue(hash, draw.emissiveTextureIndex);
    HashAppendValue(hash, draw.windEnabled);
    HashAppendValue(hash, draw.windDistributionType);
    HashAppendValue(hash, draw.windAmplitude);
    HashAppendValue(hash, draw.windFrequency);
    HashAppendValue(hash, draw.windStiffness);
    HashAppendValue(hash, draw.windGustStrength);
    HashAppendValue(hash, draw.foliageGradientEnabled);
    HashAppendValue(hash, draw.foliageRootColor);
    HashAppendValue(hash, draw.foliageTipColor);
    HashAppendValue(hash, draw.foliageGradientStrength);
    HashAppendValue(hash, draw.foliageAlbedoInfluence);
    HashAppendValue(hash, draw.grassRenderEnabled);
    HashAppendValue(hash, draw.grassShaderAssetHigh);
    HashAppendValue(hash, draw.grassShaderAssetLow);
    HashAppendValue(hash, draw.grassFloatCount);
    HashAppendBytes(hash, draw.grassFloatValues, sizeof(draw.grassFloatValues));
    HashAppendValue(hash, draw.grassVectorCount);
    HashAppendBytes(hash, draw.grassVectorValues, sizeof(draw.grassVectorValues));
    HashAppendValue(hash, draw.grassTextureCount);
    HashAppendBytes(hash, draw.grassTextureIndices, sizeof(draw.grassTextureIndices));
    return HashU64(hash);
}

struct ProceduralGrassComputeCounterGPU
{
    u32 candidateCount = 0u;
    u32 acceptedInstanceCount = 0u;
    u32 generatedInstanceCount = 0u;
    u32 droppedCount = 0u;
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
    u32 chunkCount = 0u;
};

struct ProceduralGrassComputeChunkCounterGPU
{
    u32 acceptedCount = 0u;
    u32 droppedCount = 0u;
};

struct ProceduralGrassComputePushConstants
{
    f32 terrainWorld[16] = {};
    f32 terrainWidth = 1.0f;
    f32 terrainLength = 1.0f;
    f32 terrainMaxHeight = 1.0f;
    u32 chunkCount = 0u;
    u32 maxGeneratedInstances = 0u;
    u32 terrainHeightTextureIndex = kInvalidIndex;
    u32 terrainWeightTextureIndex = kInvalidIndex;
    f32 cameraLocalX = 0.0f;
    f32 cameraLocalZ = 0.0f;
    f32 fadeDistance = 0.0f;
    f32 lodStartDistance = 0.0f;
    f32 lodEndDistance = 0.0f;
    f32 padding0 = 0.0f;
    f32 padding1 = 0.0f;
};

[[nodiscard]] u64 BuildProceduralGrassDispatchRevision(const ProceduralGrassGpuBatchDesc& batch)
{
    u64 hash = 1469598103934665603ull;
    HashAppendValue(hash, batch.generationRevision);
    HashAppendValue(hash, batch.maxGeneratedInstances);
    HashAppendValue(hash, batch.terrainHeightTextureIndex);
    HashAppendValue(hash, batch.terrainWeightTextureIndex);
    HashAppendValue(hash, batch.terrainWidth);
    HashAppendValue(hash, batch.terrainLength);
    HashAppendValue(hash, batch.terrainMaxHeight);
    HashAppendValue(hash, batch.lodStartDistance);
    HashAppendValue(hash, batch.lodEndDistance);
    HashAppendBytes(hash, batch.terrainWorld.Data(), sizeof(f32) * 16u);
    HashAppendValue(hash, batch.type.seed);
    HashAppendValue(hash, batch.type.candidatesPerAxis);
    HashAppendValue(hash, batch.type.densityMapTextureIndex);
    HashAppendValue(hash, batch.type.terrainLayerMaskCount);
    HashAppendValue(hash, batch.type.cellSize);
    HashAppendValue(hash, batch.type.density);
    HashAppendValue(hash, batch.type.cullDistance);
    HashAppendValue(hash, batch.type.jitterStrength);
    HashAppendValue(hash, batch.type.patchScale);
    HashAppendValue(hash, batch.type.patchThreshold);
    HashAppendValue(hash, batch.type.minScale);
    HashAppendValue(hash, batch.type.maxScale);
    HashAppendValue(hash, batch.type.minHeight);
    HashAppendValue(hash, batch.type.maxHeight);
    HashAppendValue(hash, batch.type.minSlope);
    HashAppendValue(hash, batch.type.maxSlope);
    HashAppendValue(hash, batch.type.surfaceOffset);
    HashAppendValue(hash, batch.type.layerBlendMode);
    HashAppendBytes(hash, batch.type.terrainLayerIndices, sizeof(batch.type.terrainLayerIndices));
    HashAppendBytes(hash, batch.type.terrainLayerMinWeights, sizeof(batch.type.terrainLayerMinWeights));
    HashAppendBytes(hash, batch.type.terrainLayerInfluences, sizeof(batch.type.terrainLayerInfluences));
    HashAppendValue(hash, batch.type.alignToSurface);
    HashAppendValue(hash, batch.type.randomYaw);
    HashAppendValue(hash, batch.type.cellRandomOffsetStrength);
    HashAppendValue(hash, batch.type.cellRotationRangeDegrees);
    HashAppendValue(hash, batch.type.densityVariationScale);
    HashAppendValue(hash, batch.type.densityVariationStrength);

    const u32 dispatchCount = static_cast<u32>(batch.dispatchChunks.Size());
    HashAppendValue(hash, dispatchCount);
    if (!batch.dispatchChunks.IsEmpty())
    {
        HashAppendBytes(
            hash,
            batch.dispatchChunks.Data(),
            sizeof(ProceduralGrassChunkDispatchGPU) * static_cast<usize>(batch.dispatchChunks.Size()));
    }

    return HashU64(hash);
}

[[nodiscard]] f32 HashToUnitFloat(u32 seed)
{
    return static_cast<f32>(HashU32(seed) & 0x00FFFFFFu) / 16777216.0f;
}

[[nodiscard]] f32 HashToRange(u32 seed, f32 minValue, f32 maxValue)
{
    return minValue + (maxValue - minValue) * HashToUnitFloat(seed);
}

[[nodiscard]] bool IsTaaMode(AntiAliasingMode mode)
{
    return mode == AntiAliasingMode::TAA;
}

[[nodiscard]] bool IsSmaaMode(AntiAliasingMode mode)
{
    return mode == AntiAliasingMode::SMAA;
}

[[nodiscard]] bool IsMsaaMode(AntiAliasingMode mode)
{
    return mode == AntiAliasingMode::MSAA
        || mode == AntiAliasingMode::MSAA2x
        || mode == AntiAliasingMode::MSAA4x
        || mode == AntiAliasingMode::MSAA8x;
}

[[nodiscard]] VkSampleCountFlagBits RequestedMsaaSamples(AntiAliasingMode mode)
{
    switch (mode)
    {
        case AntiAliasingMode::MSAA8x:
            return VK_SAMPLE_COUNT_8_BIT;
        case AntiAliasingMode::MSAA4x:
            return VK_SAMPLE_COUNT_4_BIT;
        case AntiAliasingMode::MSAA:
            return VK_SAMPLE_COUNT_2_BIT;
        default:
            return VK_SAMPLE_COUNT_1_BIT;
    }
}

[[nodiscard]] VkSampleCountFlagBits RequestedDeferredGBufferSamples(AntiAliasingMode mode)
{
    return RequestedMsaaSamples(mode);
}

[[nodiscard]] VkSampleCountFlagBits ClampSampleCountToSupported(
    VkSampleCountFlagBits requested,
    VkSampleCountFlags supported)
{
    const VkSampleCountFlagBits ordered[] =
    {
        VK_SAMPLE_COUNT_8_BIT,
        VK_SAMPLE_COUNT_4_BIT,
        VK_SAMPLE_COUNT_2_BIT,
        VK_SAMPLE_COUNT_1_BIT
    };

    bool canUseRequested = false;
    for (VkSampleCountFlagBits bits : ordered)
    {
        if (bits == requested)
        {
            canUseRequested = true;
            break;
        }
    }

    if (!canUseRequested)
    {
        requested = VK_SAMPLE_COUNT_1_BIT;
    }

    for (VkSampleCountFlagBits bits : ordered)
    {
        if (bits > requested)
        {
            continue;
        }

        if ((supported & static_cast<VkSampleCountFlags>(bits)) != 0)
        {
            return bits;
        }
    }

    return VK_SAMPLE_COUNT_1_BIT;
}

[[nodiscard]] f32 GetSmaaQualityScale(AntiAliasingMode mode)
{
    (void)mode;
    return 1.0f;
}

[[nodiscard]] i32 ComputeRectOverlapArea(
    i32 ax0, i32 ay0, i32 ax1, i32 ay1,
    i32 bx0, i32 by0, i32 bx1, i32 by1)
{
    const i32 overlapX0 = std::max(ax0, bx0);
    const i32 overlapY0 = std::max(ay0, by0);
    const i32 overlapX1 = std::min(ax1, bx1);
    const i32 overlapY1 = std::min(ay1, by1);
    if (overlapX1 <= overlapX0 || overlapY1 <= overlapY0)
    {
        return 0;
    }

    return (overlapX1 - overlapX0) * (overlapY1 - overlapY0);
}

[[nodiscard]] MonitorRefreshInfo FindActiveWindowMonitor(GLFWwindow* window)
{
    if (window == nullptr)
    {
        return {};
    }

#if defined(GEN_PLATFORM_WINDOWS)
    if (HWND hwnd = glfwGetWin32Window(window))
    {
        HMONITOR nativeMonitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        if (nativeMonitor != nullptr)
        {
            const std::uintptr_t nativeMonitorId = reinterpret_cast<std::uintptr_t>(nativeMonitor);
            MONITORINFOEXW nativeInfo{};
            nativeInfo.cbSize = sizeof(nativeInfo);
            const bool hasNativeInfo = (GetMonitorInfoW(nativeMonitor, &nativeInfo) == TRUE);

            f32 nativeRefreshHz = 0.0f;
            if (hasNativeInfo)
            {
                DEVMODEW dm{};
                dm.dmSize = sizeof(dm);
                if (EnumDisplaySettingsW(nativeInfo.szDevice, ENUM_CURRENT_SETTINGS, &dm) == TRUE)
                {
                    if (dm.dmDisplayFrequency > 1u)
                    {
                        nativeRefreshHz = static_cast<f32>(dm.dmDisplayFrequency);
                    }
                }
            }

            int monitorCount = 0;
            GLFWmonitor** monitors = glfwGetMonitors(&monitorCount);
            if (monitors != nullptr)
            {
                for (int i = 0; i < monitorCount; ++i)
                {
                    GLFWmonitor* monitor = monitors[i];
                    if (monitor == nullptr)
                    {
                        continue;
                    }

                    int mx = 0;
                    int my = 0;
                    glfwGetMonitorPos(monitor, &mx, &my);
                    const GLFWvidmode* mode = glfwGetVideoMode(monitor);
                    if (mode == nullptr)
                    {
                        continue;
                    }

                    if (hasNativeInfo)
                    {
                        const RECT& r = nativeInfo.rcMonitor;
                        const bool sameRect =
                            (mx == r.left) &&
                            (my == r.top) &&
                            (mode->width == (r.right - r.left)) &&
                            (mode->height == (r.bottom - r.top));
                        if (sameRect)
                        {
                            const f32 refreshHz =
                                (nativeRefreshHz > 1.0f) ? nativeRefreshHz : static_cast<f32>(mode->refreshRate);
                            return { monitor, refreshHz, nativeMonitorId };
                        }
                    }
                }
            }

            // If native monitor->GLFW mapping did not match, still return authoritative native refresh.
            if (nativeRefreshHz > 1.0f)
            {
                return { nullptr, nativeRefreshHz, nativeMonitorId };
            }
        }
    }
#endif

    GLFWmonitor* fullscreenMonitor = glfwGetWindowMonitor(window);
    if (fullscreenMonitor != nullptr)
    {
        const GLFWvidmode* mode = glfwGetVideoMode(fullscreenMonitor);
        return { fullscreenMonitor, (mode != nullptr) ? static_cast<f32>(mode->refreshRate) : 0.0f, 0u };
    }

    int wx = 0;
    int wy = 0;
    int ww = 0;
    int wh = 0;
    glfwGetWindowPos(window, &wx, &wy);
    glfwGetWindowSize(window, &ww, &wh);

    if (ww <= 0 || wh <= 0)
    {
        GLFWmonitor* primary = glfwGetPrimaryMonitor();
        const GLFWvidmode* mode = (primary != nullptr) ? glfwGetVideoMode(primary) : nullptr;
        return { primary, (mode != nullptr) ? static_cast<f32>(mode->refreshRate) : 0.0f, 0u };
    }

    int monitorCount = 0;
    GLFWmonitor** monitors = glfwGetMonitors(&monitorCount);
    GLFWmonitor* bestMonitor = nullptr;
    i32 bestOverlapArea = -1;

    if (monitors != nullptr)
    {
        for (int i = 0; i < monitorCount; ++i)
        {
            GLFWmonitor* monitor = monitors[i];
            if (monitor == nullptr)
            {
                continue;
            }

            int mx = 0;
            int my = 0;
            glfwGetMonitorPos(monitor, &mx, &my);

            const GLFWvidmode* mode = glfwGetVideoMode(monitor);
            if (mode == nullptr)
            {
                continue;
            }

            const i32 overlapArea = ComputeRectOverlapArea(
                wx,
                wy,
                wx + ww,
                wy + wh,
                mx,
                my,
                mx + mode->width,
                my + mode->height);

            if (overlapArea > bestOverlapArea)
            {
                bestOverlapArea = overlapArea;
                bestMonitor = monitor;
            }
        }
    }

    if (bestMonitor == nullptr)
    {
        bestMonitor = glfwGetPrimaryMonitor();
    }

    const GLFWvidmode* bestMode = (bestMonitor != nullptr) ? glfwGetVideoMode(bestMonitor) : nullptr;
    return { bestMonitor, (bestMode != nullptr) ? static_cast<f32>(bestMode->refreshRate) : 0.0f, 0u };
}

[[nodiscard]] f32 FindGpuSampleMs(const Runtime::FrameProfileData& frame, const char* name)
{
    for (const Runtime::ProfileSample& sample : frame.gpuSamples)
    {
        if (sample.name == name)
        {
            return sample.durationMs;
        }
    }

    return 0.0f;
}

[[nodiscard]] u64 BuildSubMeshBlasKey(u64 meshKey, u32 indexOffset, u32 indexCount)
{
    // 64-bit mix (splitmix64-inspired) over mesh key + submesh range.
    u64 x = meshKey ^ (static_cast<u64>(indexOffset) << 32ull) ^ static_cast<u64>(indexCount);
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30ull)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27ull)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31ull);
}

[[nodiscard]] f32 ComputeMatrixL1Delta(const Mat4x4& a, const Mat4x4& b)
{
    const f32* pa = a.Data();
    const f32* pb = b.Data();
    f32 sum = 0.0f;
    for (u32 i = 0; i < 16; ++i)
    {
        sum += std::fabs(pa[i] - pb[i]);
    }
    return sum * (1.0f / 16.0f);
}

[[nodiscard]] u32 BuildRTShadowCullingFlags(const RTShadowFeatureToggles& toggles)
{
    u32 flags = 0u;
    if (toggles.enableBackfaceCulling)
    {
        flags |= RTShadowCull_Backface;
    }
    if (toggles.enableShadowDistanceCulling)
    {
        flags |= RTShadowCull_ShadowDistance;
    }
    if (toggles.enableShadowLod)
    {
        flags |= RTShadowCull_ShadowLod;
    }
    if (toggles.enableSkipRaysFullyLit)
    {
        flags |= RTShadowCull_SkipFullyLit;
    }
    return flags;
}

[[nodiscard]] RendererPresentMode ToRendererPresentMode(VkPresentModeKHR mode)
{
    switch (mode)
    {
    case VK_PRESENT_MODE_FIFO_KHR:
        return RendererPresentMode::Fifo;
    case VK_PRESENT_MODE_MAILBOX_KHR:
        return RendererPresentMode::Mailbox;
    case VK_PRESENT_MODE_IMMEDIATE_KHR:
        return RendererPresentMode::Immediate;
    case VK_PRESENT_MODE_FIFO_RELAXED_KHR:
        return RendererPresentMode::FifoRelaxed;
    default:
        return RendererPresentMode::Unknown;
    }
}

[[nodiscard]] bool PresentModeNeedsCpuRefreshPacing(VkPresentModeKHR mode)
{
    // Mailbox is tear-free but does not naturally block to the refresh cadence.
    // FIFO/FIFO_RELAXED are already paced by the presentation engine.
    return mode == VK_PRESENT_MODE_MAILBOX_KHR;
}

[[nodiscard]] f32 HaltonSequence(u32 index, u32 base)
{
    f32 result = 0.0f;
    f32 invBase = 1.0f / static_cast<f32>(base);
    f32 fraction = invBase;

    while (index > 0u)
    {
        result += fraction * static_cast<f32>(index % base);
        index /= base;
        fraction *= invBase;
    }

    return result;
}

[[nodiscard]] Mat4x4 BuildJitteredProjection(const Mat4x4& projection, f32 jitterNdcX, f32 jitterNdcY)
{
    Mat4x4 jittered = projection;
    // Jitter is applied in clip-space projection terms (row-major accessor).
    jittered(0, 2) += jitterNdcX;
    jittered(1, 2) += jitterNdcY;
    return jittered;
}
}

// ── PIMPL Implementation ────────────────────────────────────────────────────

struct Renderer::Impl
{
    struct StridePipelineEntry
    {
        u32            vertexStride = 0;
        CachedPipeline pipeline{};
        bool           valid = false;
    };

    struct SceneMeshCacheEntry
    {
        u64          meshKey = 0;
        u64          sharedIndexBufferKey = 0;
        VulkanBuffer vertexBuffer{};
        VulkanBuffer indexBuffer{};
        u32          vertexCount = 0;
        u32          vertexStride = 0;
        u32          indexCount = 0;
        bool         usesSharedIndexBuffer = false;
        bool         valid = false;
    };

    struct SharedIndexBufferEntry
    {
        u64          sharedIndexBufferKey = 0;
        VulkanBuffer indexBuffer{};
        u32          indexCount = 0;
        u32          indexElementSize = 0;
        bool         valid = false;
    };

    struct SceneDrawItem
    {
        u32   meshCacheIndex = 0;
        u32   indexOffset = 0;
        u32   indexCount = 0;
        bool  castShadows = true;
        bool  isFoliage = false;
        bool  enableSkinning = false;
        u32   bonePaletteOffset = 0;
        u32   boneCount = 0;
        Mat4x4 model = Mat4x4::Identity();
        f32   transparentSortDistanceSq = 0.0f;
        Mat4x4 rayTracingModel = Mat4x4::Identity();
        bool  hasRayTracingModelOverride = false;
        u32   textureIndex = 0;
        Vec4  baseColor = Vec4::One();
        u32   materialType = 0;
        f32   roughness = 0.5f;
        f32   specular = 0.5f;
        f32   metallic = 0.0f;
        bool  twoSided = false;
        u32   alphaType = 0;
        f32   alphaCutoff = 0.5f;
        u32   uvType = 0;
        Vec2  uvTiling = Vec2::One();
        Vec2  uvOffset = Vec2::Zero();
        Vec2  uvScrollSpeed = Vec2::Zero();
        f32   uvRotationSpeed = 0.0f;
        Vec3  emissiveColor = Vec3::Zero();
        f32   emissiveIntensity = 1.0f;
        u32   emissiveTextureIndex = kInvalidIndex;
        bool  windEnabled = false;
        u32   windDistributionType = 0;
        f32   windAmplitude = 0.04f;
        f32   windFrequency = 1.0f;
        f32   windStiffness = 0.35f;
        f32   windGustStrength = 0.20f;
        bool  foliageGradientEnabled = false;
        Vec3  foliageRootColor = Vec3(0.20f, 0.25f, 0.05f);
        Vec3  foliageTipColor = Vec3(0.55f, 0.65f, 0.12f);
        f32   foliageGradientStrength = 1.0f;
        f32   foliageAlbedoInfluence = 1.0f;
        bool  useTerrainPipeline = false;
        u32   terrainPaintLayerCount = 0;
        u32   terrainSplatMapCount = 0;
        u32   terrainSplatTextureIndices[BindlessMeshDrawDesc::kMaxTerrainSplatMaps] = {};
        u32   terrainLayerAlbedoTextureIndices[BindlessMeshDrawDesc::kMaxTerrainPaintLayers] = {};
        u32   terrainLayerNormalTextureIndices[BindlessMeshDrawDesc::kMaxTerrainPaintLayers] = {};
        u32   terrainLayerOrmTextureIndices[BindlessMeshDrawDesc::kMaxTerrainPaintLayers] = {};
        Vec4  terrainLayerBaseColors[BindlessMeshDrawDesc::kMaxTerrainPaintLayers] = {};
        f32   terrainLayerTiling[BindlessMeshDrawDesc::kMaxTerrainPaintLayers] = {};
        bool  grassRenderEnabled = false;
        u32   grassShaderAssetHigh = 0u;
        u32   grassShaderAssetLow = 0u;
        u32   grassFloatCount = 0u;
        f32   grassFloatValues[BindlessMeshDrawDesc::kMaxGrassFloatParameters] = {};
        u32   grassVectorCount = 0u;
        Vec4  grassVectorValues[BindlessMeshDrawDesc::kMaxGrassVectorParameters] = {};
        u32   grassTextureCount = 0u;
        u32   grassTextureIndices[BindlessMeshDrawDesc::kMaxGrassTextureParameters] = {};
        u32   debugDrawMode = 0;
        u32   editorSelectionObjectId = 0;
        u32   editorSelectionFlags = 0;
    };

    struct GrassRenderBatch
    {
        struct ProceduralGrassGpuPayload
        {
            std::vector<ProceduralGrassChunkDispatchGPU> dispatchChunks{};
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
            u32 terrainHeightTextureIndex = kInvalidIndex;
            u32 terrainWeightTextureIndex = kInvalidIndex;
            u32 maxGeneratedInstances = 0u;
            u64 generationRevision = 0ull;
            u64 dispatchRevision = 0ull;
        };

        struct GrassResolvedRenderState
        {
            VkPipeline pipeline = VK_NULL_HANDLE;
            VkPipeline shadowPipeline = VK_NULL_HANDLE;
            VkPipeline gbufferPipeline = VK_NULL_HANDLE;
            VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;

            VkDescriptorSet materialDescriptorSet = VK_NULL_HANDLE;
            VkDescriptorSet bindlessDescriptorSet = VK_NULL_HANDLE;

            VkBuffer vertexBuffer = VK_NULL_HANDLE;
            VkBuffer indexBuffer = VK_NULL_HANDLE;
            VkBuffer instanceBuffer = VK_NULL_HANDLE;

            VkDeviceSize vertexOffset = 0;
            VkDeviceSize instanceOffset = 0;

            u32 indexCount = 0;
            u32 instanceCount = 0;
            u32 firstIndex = 0;
            i32 vertexOffsetIndex = 0;
            u32 lod = 0;
        };

        u64 batchKey = 0ull;
        u64 uploadRevision = 0ull;
        u64 meshHandle = 0;
        u64 materialHandle = 0;
        u64 shaderHandle = 0;

        VulkanBuffer instanceBuffer{};

        u32 instanceCount = 0;
        u32 indexCount = 0;
        u32 firstIndex = 0;
        i32 vertexOffset = 0;

        bool castShadows = false;

        u32 meshCacheIndex = kInvalidIndex;
        u32 firstDrawIndex = 0;
        SceneDrawItem templateDraw{};
        bool grassRenderEnabled = false;
        std::vector<Mat4x4> instances{};
        bool gpuProcedural = false;
        ProceduralGrassGpuPayload gpuPayload{};
        VulkanBuffer gpuTileDispatchBuffer{};
        VulkanBuffer gpuTypeBuffer{};
        VulkanBuffer gpuCounterBuffer{};
        VulkanBuffer gpuIndirectBuffer{};
        VkDescriptorSet gpuComputeSet = VK_NULL_HANDLE;
        u64 gpuResourceRevision = 0ull;
        u32 gpuIndirectDrawCount = 0u;
        u32 gpuGeneratedCount = 0u;
        u32 gpuAcceptedCount = 0u;
        u32 gpuDroppedCount = 0u;
        bool debugDisableWind = false;
        bool debugForceSimpleWind = false;
        bool gpuGenerationRecordedThisFrame = false;
        GrassResolvedRenderState resolvedState{};
        u64 resolvedStateRevision = 0ull;
        bool resolvedStateDirty = true;
        u64 submittedFrameId = 0ull;
    };

    struct PickReadbackSlot
    {
        VulkanBuffer buffer{};
        bool         pending = false;
    };

    struct EditorBoundsDrawItem
    {
        EditorWirePrimitive primitive = EditorWirePrimitive::Cube;
        Mat4x4 transform = Mat4x4::Identity();
        Vec4   color = Vec4(1.0f, 0.7f, 0.2f, 1.0f);
    };

    struct RuntimeTextureEntry
    {
        VulkanImage image{};
        u32         textureIndex = kInvalidIndex;
        VkDescriptorSet imguiDesc = VK_NULL_HANDLE;
        bool        valid = false;
    };

    struct FrameRetireQueue
    {
        static constexpr u32 kMaxRetiredBuffers = 64;
        static constexpr u32 kMaxRetiredImages = 64;
        static constexpr u32 kMaxRetiredTextureSlots = 64;

        VulkanBuffer retiredBuffers[kMaxRetiredBuffers]{};
        u32          retiredBufferCount = 0;

        VulkanImage  retiredImages[kMaxRetiredImages]{};
        u32          retiredImageCount = 0;

        u32          retiredTextureSlots[kMaxRetiredTextureSlots]{};
        u32          retiredTextureSlotCount = 0;
    };

    VulkanDevice    device;
    VulkanSwapchain swapchain;
    VulkanSync      sync;
    VulkanCommands  commands;
    VkCommandPool   uploadCommandPool = VK_NULL_HANDLE;
    VulkanMemory    memory;
    VulkanShader    shader;
    VulkanPipeline  pipeline;
    VulkanBindless  bindless;
    FrameGraphBuilder frameGraph;   ///< Phase 9: declarative render pass management.

    u32 imageIndex = 0;
    GLFWwindow* window = nullptr;   ///< Stored for ImGui GLFW backend init.

    // ── Triangle resources (Phase 7) ───────────────────────────────────────
    ShaderModule    triangleVert{};
    ShaderModule    triangleFrag{};
    CachedPipeline  trianglePipeline{};
    VulkanBuffer    triangleVertexBuffer{};
    bool            triangleReady = false;

    // ── Bindless quad resources (Phase 8) ─────────────────────────────────
    ShaderModule    bindlessVert{};
    ShaderModule    bindlessSkinnedVert{};
    ShaderModule    grassBindlessVert{};   ///< Grass main + gbuffer vertex shader (instance buffer path).
    ShaderModule    grassShadowVert{};     ///< Grass shadow vertex shader (instance buffer path).
    ShaderModule    proceduralGrassGenerateComp{};
    ShaderModule    bindlessFrag{};
    ShaderModule    terrainVert{};
    ShaderModule    terrainFrag{};
    CachedPipeline  bindlessPipeline{};
    CachedPipeline  bindlessSkinnedPipeline{};
    CachedPipeline  terrainPipeline{};
    CachedPipeline  bindlessWirePipeline{};
    CachedPipeline  bindlessRefractionPipeline{};
    CachedPipeline  bindlessRefractionSkinnedPipeline{};
    CachedPipeline  bindlessTransparentPipeline{};
    CachedPipeline  bindlessTransparentSkinnedPipeline{};
    ShaderModule    gbufferFrag{};
    CachedPipeline  gbufferPipeline{};
    CachedPipeline  gbufferSkinnedPipeline{};
    CachedPipeline  grassBindlessPipeline{};   ///< Grass main-pass pipeline (instance buffer path).
    CachedPipeline  grassShadowPipeline{};     ///< Grass shadow pipeline  (instance buffer path).
    CachedPipeline  grassGbufferPipeline{};    ///< Grass GBuffer pipeline  (instance buffer path).
    VkDescriptorSetLayout proceduralGrassComputeSetLayout = VK_NULL_HANDLE;
    VkPipelineLayout proceduralGrassComputePipelineLayout = VK_NULL_HANDLE;
    VkPipeline proceduralGrassComputePipeline = VK_NULL_HANDLE;
    VulkanDescriptorPool proceduralGrassComputeDescriptorPool{};
    ShaderModule    deferredLightingFrag{};
    CachedPipeline  deferredLightingPipeline{};
    ShaderModule    deferredMsaaResolveFrag{};
    CachedPipeline  deferredMsaaResolvePipeline{};
    ShaderModule    transparentRefractionFrag{};
    VkDescriptorSetLayout deferredMsaaResolveSetLayout = VK_NULL_HANDLE;
    VkPipelineLayout deferredMsaaResolvePipelineLayout = VK_NULL_HANDLE;
    VulkanDescriptorPool deferredMsaaResolveDescriptorPool{};
    VkDescriptorSet deferredMsaaResolveSet = VK_NULL_HANDLE;
    bool            deferredMsaaResolveReady = false;
    ShaderModule    selectionIdFrag{};
    CachedPipeline  selectionIdPipeline{};
    CachedPipeline  selectionIdSkinnedPipeline{};
    ShaderModule    selectionMaskVert{};
    ShaderModule    selectionMaskFrag{};
    CachedPipeline  selectionMaskPipeline{};
    CachedPipeline  selectionMaskSkinnedPipeline{};
    ShaderModule    fullscreenTriVert{};
    ShaderModule    selectionEdgeFrag{};
    CachedPipeline  selectionEdgePipeline{};
    ShaderModule    selectionCompositeFrag{};
    CachedPipeline  selectionCompositePipeline{};
    ShaderModule    skyboxFrag{};
    CachedPipeline  skyboxPipeline{};
    ShaderModule    depthDebugFrag{};
    CachedPipeline  depthDebugPipeline{};
    ShaderModule    ssaoFrag{};
    CachedPipeline  ssaoPipeline{};
    ShaderModule    ssaoBlurFrag{};
    CachedPipeline  ssaoBlurPipeline{};
    ShaderModule    ssaoCompositeFrag{};
    CachedPipeline  ssaoCompositePipeline{};
    ShaderModule    bloomExtractFrag{};
    CachedPipeline  bloomExtractPipeline{};
    ShaderModule    bloomCompositeFrag{};
    CachedPipeline  bloomCompositePipeline{};
    ShaderModule    tonemapDisplayFrag{};
    CachedPipeline  tonemapDisplayPipeline{};
    ShaderModule    fxaaFrag{};
    CachedPipeline  fxaaPipeline{};
    ShaderModule    taaFrag{};
    CachedPipeline  taaPipeline{};
    ShaderModule    smaaEdgeFrag{};
    CachedPipeline  smaaEdgePipeline{};
    ShaderModule    smaaBlendFrag{};
    CachedPipeline  smaaBlendPipeline{};
    ShaderModule    smaaNeighborhoodFrag{};
    CachedPipeline  smaaNeighborhoodPipeline{};
    ShaderModule    editorBoundsVert{};
    ShaderModule    editorBoundsFrag{};
    CachedPipeline  editorBoundsPipeline{};
    VulkanBuffer    quadVertexBuffer{};
    VulkanBuffer    quadIndexBuffer{};
    VulkanBuffer    editorWireVertexBuffers[kEditorWirePrimitiveCount]{};
    VulkanBuffer    editorWireIndexBuffers[kEditorWirePrimitiveCount]{};
    VulkanImage     testTexture{};
    bool            bindlessReady = false;
    bool            editorWireReady[kEditorWirePrimitiveCount]{};
    u32             editorWireIndexCount[kEditorWirePrimitiveCount]{};

    // ── ImGui resources (Phase 11.7) ────────────────────────────────────
    VkDescriptorPool imguiDescriptorPool = VK_NULL_HANDLE;
    bool             imguiInitialized    = false;

    // ── Camera (Phase 11.5d) ────────────────────────────────────────────
    Mat4x4 viewProjection;   ///< Current frame view-projection matrix.
    Mat4x4 viewMatrix;
    Mat4x4 projMatrix;
    Mat4x4 taaPrevUnjitteredViewProjection = Mat4x4::Identity();
    f32    taaPrevJitterNdcX = 0.0f;
    f32    taaPrevJitterNdcY = 0.0f;
    bool   taaCameraStateValid = false;
    Vec3   cameraPosition;
    f32    cameraNearZ = 0.1f;
    f32    cameraFarZ  = 20000.0f;

    // ── Scene bindless mesh submission (Phase 14) ───────────────────────
    SceneMeshCacheEntry sceneMeshCache[kMaxCachedSceneMeshes]{};
    u32                 sceneMeshCacheCount = 0;
    std::unordered_map<u64, u32> sceneMeshCacheMap; ///< meshKey -> cache index for O(1) lookup.
    SharedIndexBufferEntry sharedIndexBufferCache[kMaxCachedSceneMeshes]{};
    u32                 sharedIndexBufferCacheCount = 0;
    std::unordered_map<u64, u32> sharedIndexBufferCacheMap; ///< shared index key -> cache index.
    u64                 lastSubmittedMeshKey = 0;
    u32                 lastSubmittedMeshCacheIndex = kInvalidIndex;
    bool                sceneMeshCacheOverflowWarned = false;
    SceneDrawItem       sceneDrawQueue[kMaxSceneDrawsPerFrame]{};
    u32                 sceneDrawCount = 0;
    SceneDrawItem       foliageDrawQueue[kMaxSceneDrawsPerFrame]{};
    u32                 foliageDrawCount = 0;
    SceneDrawItem       grassDrawQueue[kMaxSceneDrawsPerFrame]{};
    u32                 grassDrawCount = 0;
    std::unordered_map<u64, GrassRenderBatch> foliageHismBatchCache{};
    std::vector<u64> submittedFoliageHismBatchKeys{};
    std::vector<GrassRenderBatch*> submittedGrassBatchList{};
    u64 submittedGrassBatchOrderHash = 0ull;
    u32 submittedGrassBatchCountSnapshot = 0u;
    bool submittedGrassBatchSortDirty = true;
    u32                 grassBatchDrawRecordCount = 0;
    bool                grassBatchesPrepared = false;
    u32                 selectedSceneDrawIndices[kMaxSceneDrawsPerFrame]{};
    u32                 selectedSceneDrawCount = 0;
    u32                 sceneIndirectCommandFirstDraw[kMaxSceneDrawsPerFrame]{};
    u32                 sceneIndirectCommandCount = 0;
    EditorBoundsDrawItem editorBoundsDrawQueue[kMaxEditorBoundsDraws]{};
    u32                 editorBoundsDrawCount = 0;
    bool                sceneDrawQueueOverflowWarned = false;
    bool                foliageDrawQueueOverflowWarned = false;
    bool                grassDrawQueueOverflowWarned = false;
    GpuTransform        sceneGpuTransforms[kMaxSceneDrawsPerFrame]{};
    GpuMaterial         sceneGpuMaterials[kMaxSceneDrawsPerFrame]{};
    GpuSelectionMetadata sceneGpuSelection[kMaxSceneDrawsPerFrame]{};
    GpuDrawParameters   sceneGpuDrawParameters[kMaxSceneDrawsPerFrame]{};
    Mat4x4              sceneGpuBoneMatrices[kMaxBoneMatricesPerFrame]{};
    u32                 sceneGpuBoneMatrixCount = 0;
    VulkanBuffer        sceneIndirectBuffers[kMaxFramesInFlight]{};
    StridePipelineEntry bindlessStridePipelines[kMaxStridePipelineVariants]{};
    u32                 bindlessStridePipelineCount = 0;
    StridePipelineEntry terrainStridePipelines[kMaxStridePipelineVariants]{};
    u32                 terrainStridePipelineCount = 0;
    StridePipelineEntry bindlessRefractionStridePipelines[kMaxStridePipelineVariants]{};
    u32                 bindlessRefractionStridePipelineCount = 0;
    StridePipelineEntry bindlessTransparentStridePipelines[kMaxStridePipelineVariants]{};
    u32                 bindlessTransparentStridePipelineCount = 0;
    StridePipelineEntry gbufferStridePipelines[kMaxStridePipelineVariants]{};
    u32                 gbufferStridePipelineCount = 0;
    StridePipelineEntry selectionIdStridePipelines[kMaxStridePipelineVariants]{};
    u32                 selectionIdStridePipelineCount = 0;
    StridePipelineEntry selectionMaskStridePipelines[kMaxStridePipelineVariants]{};
    u32                 selectionMaskStridePipelineCount = 0;
    RuntimeTextureEntry runtimeTextures[kMaxRuntimeTextures]{};
    u32                 runtimeTextureCount = 0;
    FrameRetireQueue    retireQueues[kMaxFramesInFlight]{};

    // ── Shadow Mapping (Phase 15) ────────────────────────────────────────
    static constexpr u32 kShadowCascadeCount = 4;
    static constexpr u32 kShadowCascadeRes   = 2048;
    static constexpr u32 kShadowAtlasSize    = kShadowCascadeRes * 2;

    VulkanImage     shadowAtlas{};
    VkSampler       shadowSampler = VK_NULL_HANDLE;
    u32             shadowAtlasTexIndex = kInvalidIndex;
    ShaderModule    shadowVert{};
    ShaderModule    shadowSkinnedVert{};
    ShaderModule    shadowFrag{};
    CachedPipeline  shadowPipeline{};
    CachedPipeline  shadowSkinnedPipeline{};
    bool            shadowReady = false;
    VkImageLayout   shadowAtlasLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    StridePipelineEntry shadowStridePipelines[kMaxStridePipelineVariants]{};
    u32                 shadowStridePipelineCount = 0;
    StridePipelineEntry grassBindlessStridePipelines[kMaxStridePipelineVariants]{};
    u32                 grassBindlessStridePipelineCount = 0;
    StridePipelineEntry grassGbufferStridePipelines[kMaxStridePipelineVariants]{};
    u32                 grassGbufferStridePipelineCount = 0;
    StridePipelineEntry grassShadowStridePipelines[kMaxStridePipelineVariants]{};
    u32                 grassShadowStridePipelineCount = 0;

    // Directional light params (set per frame)
    Vec3 lightDirection  = Vec3(0.3f, -1.0f, 0.2f).NormalizedSafe();
    Vec3 lightColor      = Vec3::One();
    f32  lightIntensity  = 1.0f;
    bool lightCastShadows = false;
    f32  shadowBias       = 0.002f;
    f32  shadowNormalBias = 0.02f;
    f32  cascadeSplitLambda = 0.85f;
    f32  shadowDistance   = 50.0f;
    bool dynamicShadowDistanceScaling = false;

    // Computed CSM data
    Mat4x4 cascadeViewProj[4]{};
    f32    cascadeSplitDistances[4]{};

    // Local/ambient lighting payloads (submitted each frame by runtime/editor).
    PointLightData pointLights[kMaxPointLights]{};
    SpotLightData  spotLights[kMaxSpotLights]{};
    u32            pointLightCount = 0;
    u32            spotLightCount = 0;
    SkylightData   skylight{};
    SkyboxData     skybox{};
    bool           ssaoEnabled = false;
    f32            ssaoRadius = 0.75f;
    f32            ssaoBias = 0.025f;
    f32            ssaoIntensity = 1.0f;
    PostProcessStageSettings postProcessSettings{};
    WindSettings windSettings{};
    f32 windTimeSeconds = 0.0f;
    bool windTimeInitialized = false;
    std::chrono::steady_clock::time_point windLastUpdateTime{};
    VkSampleCountFlagBits gbufferSampleCount = VK_SAMPLE_COUNT_1_BIT;

    // Per-frame draw/batch counters used by editor overlay APIs.
    u32 lastFrameDrawCallCount = 0;
    u32 lastFrameBatchCount = 0;
    u32 lastFrameLogicalDrawCount = 0;
    u32 lastFrameSceneItemCount = 0;
    u32 lastFrameStaticBatchCount = 0;
    u32 lastFrameDynamicBatchCount = 0;
    BindlessMeshStats lastFrameBindlessMeshStats{};
    ProceduralGrassGpuDebugStats lastFrameProceduralGrassGpuDebugStats{};
    RendererFrameDiagnostics lastFrameDiagnostics{};
    u32 frameInstancedBatchCount = 0;
    u32 frameSceneDrawCommandCount = 0;
    u32 frameSceneLogicalDrawCount = 0;
    f32 beginFrameFenceWaitMs = 0.0f;
    f32 beginFrameAcquireMs = 0.0f;
    f32 beginFrameCpuMs = 0.0f;
    bool frameRenderingActive = false;
    u32 retireFrameIndex = 0;
    bool queueWaitIdleWarningEmitted = false;
    bool deviceWaitIdleWarningEmitted = false;

    [[nodiscard]] bool EnsureSceneMeshResident(const BindlessMeshResidentDesc& mesh,
                                               u32& outCacheIndex);
    void InvalidateSceneMeshResident(u64 meshKey);

    void ResetPresentPacingHistory()
    {
        presentedFpsEwma = 0.0f;
        presentIntervalCount = 0u;
        presentIntervalCursor = 0u;
        hasLastPresentTime = false;
        hasNextPacedFrameTime = false;
    }

    void RecordSceneDrawCommand(u32 logicalDrawCount = 1u)
    {
        ++frameSceneDrawCommandCount;
        frameSceneLogicalDrawCount += logicalDrawCount;
    }

    // Renderer pacing statistics used by GetFrameStats().
    u64 beginFrameAttempts = 0;
    u64 beginFrameAccepted = 0;
    u64 presentedFrames = 0;
    std::chrono::steady_clock::time_point statsStartTime{};
    std::chrono::steady_clock::time_point lastPresentTime{};
    bool hasLastPresentTime = false;
    static constexpr u32 kPresentIntervalHistory = 120;
    f32 presentIntervalsMs[kPresentIntervalHistory]{};
    u32 presentIntervalCount = 0;
    u32 presentIntervalCursor = 0;
    f32 presentedFpsEwma = 0.0f;
    GLFWmonitor* activeMonitor = nullptr;
    f32          activeMonitorRefreshHz = 0.0f;
    std::uintptr_t activeNativeMonitorId = 0;
    u32          monitorSwitchCooldownFrames = 0;
    std::chrono::steady_clock::time_point nextPacedFrameTime{};
    bool         hasNextPacedFrameTime = false;

    // ── Ray-Traced Shadows (Phase 15-RT) ─────────────────────────────────
    VulkanRTCapability    rtCapability;
    VulkanAccelStructure  accelStructure;
    VulkanRTShadows       rtShadows;
    VulkanShadowDenoiser  shadowDenoiser;
    bool                  rtShadowReady = false;
    bool                  rtShadowValid = false;
    u32                   rtShadowTexIndex = kInvalidIndex;
    VkSampler             rtShadowSampler = VK_NULL_HANDLE;
    Mat4x4                rtShadowSampleViewProj = Mat4x4::Identity();
    Mat4x4                rtShadowPrevSampleViewProj = Mat4x4::Identity();
    bool                  csmDebugEnabled = false;  ///< When true, use debug CSM path instead of RT.
    bool                  rtShadowStressMode = false;
    RTShadowFeatureToggles rtShadowFeatureToggles{};
    RTShadowDrawMetadata  rtShadowDrawMetadata[kMaxSceneDrawsPerFrame]{};
    u32                   rtShadowDrawMetadataCount = 0;

    // ── Offscreen Viewport (Phase 16.5) ──────────────────────────────────
    VulkanImage     viewportColor{};
    VulkanImage     viewportDepth{};
    VulkanImage     viewportDepthMsaa{};
    VulkanImage     gbufferAlbedoAo{};
    VulkanImage     gbufferAlbedoAoMsaa{};
    VulkanImage     gbufferNormal{};
    VulkanImage     gbufferNormalMsaa{};
    VulkanImage     gbufferMetallic{};
    VulkanImage     gbufferMetallicMsaa{};
    VulkanImage     gbufferRoughness{};
    VulkanImage     gbufferRoughnessMsaa{};
    VulkanImage     gbufferEmissive{};
    VulkanImage     gbufferEmissiveMsaa{};
    VulkanImage     gbufferMaterialMeta{};
    VulkanImage     gbufferMaterialMetaMsaa{};
    VulkanImage     depthDebug{};
    VulkanImage     ssaoRaw{};
    VulkanImage     ssaoBlur{};
    VulkanImage     bloomDebug{};
    VulkanImage     bloomColor{};
    VulkanImage     refractionSceneColor{};
    VulkanImage     tonemapColor{};
    VulkanImage     taaColor{};
    VulkanImage     taaHistoryColor{};
    VulkanImage     taaHistoryDepth{};
    VulkanImage     smaaEdges{};
    VulkanImage     smaaBlend{};
    VulkanImage     fxaaColor{};
    VulkanImage     smaaColor{};
    VulkanImage     selectionPickColor{};
    VulkanImage     selectionPickDepth{};
    VulkanImage     selectionMask{};
    VulkanImage     selectionEdge{};
    VkSampler       viewportSampler   = VK_NULL_HANDLE;
    VkDescriptorSet viewportImGuiDesc = VK_NULL_HANDLE;
    VkDescriptorSet viewportDepthImGuiDesc = VK_NULL_HANDLE;
    VkDescriptorSet gbufferAlbedoAoImGuiDesc = VK_NULL_HANDLE;
    VkDescriptorSet gbufferNormalImGuiDesc = VK_NULL_HANDLE;
    VkDescriptorSet gbufferMetallicImGuiDesc = VK_NULL_HANDLE;
    VkDescriptorSet gbufferRoughnessImGuiDesc = VK_NULL_HANDLE;
    VkDescriptorSet gbufferEmissiveImGuiDesc = VK_NULL_HANDLE;
    VkDescriptorSet depthDebugImGuiDesc = VK_NULL_HANDLE;
    VkDescriptorSet ssaoRawImGuiDesc = VK_NULL_HANDLE;
    VkDescriptorSet ssaoBlurImGuiDesc = VK_NULL_HANDLE;
    VkDescriptorSet bloomDebugImGuiDesc = VK_NULL_HANDLE;
    VkDescriptorSet bloomColorImGuiDesc = VK_NULL_HANDLE;
    VkDescriptorSet tonemapImGuiDesc = VK_NULL_HANDLE;
    VkDescriptorSet fxaaImGuiDesc = VK_NULL_HANDLE;
    VkDescriptorSet taaImGuiDesc = VK_NULL_HANDLE;
    VkDescriptorSet smaaImGuiDesc = VK_NULL_HANDLE;
    VkDescriptorSet selectionPickImGuiDesc = VK_NULL_HANDLE;
    VkDescriptorSet selectionMaskImGuiDesc = VK_NULL_HANDLE;
    VkDescriptorSet selectionEdgeImGuiDesc = VK_NULL_HANDLE;
    VkImageLayout   viewportColorLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout   viewportDepthLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout   gbufferAlbedoAoLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout   gbufferNormalLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout   gbufferMetallicLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout   gbufferRoughnessLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout   gbufferEmissiveLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout   gbufferMaterialMetaLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout   depthDebugLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout   ssaoRawLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout   ssaoBlurLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout   bloomDebugLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout   bloomColorLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout   refractionSceneColorLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout   tonemapColorLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout   taaColorLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout   taaHistoryColorLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout   taaHistoryDepthLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout   smaaEdgesLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout   smaaBlendLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout   fxaaColorLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout   smaaColorLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout   selectionPickColorLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout   selectionPickDepthLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout   selectionMaskLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout   selectionEdgeLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    u32             viewportWidth     = 0;
    u32             viewportHeight    = 0;
    u32             ssaoWidth         = 0;
    u32             ssaoHeight        = 0;
    u32             selectionPickWidth = 0;
    u32             selectionPickHeight = 0;
    u32             viewportColorTexIndex = kInvalidIndex;
    u32             viewportDepthTexIndex = kInvalidIndex;
    u32             gbufferAlbedoAoTexIndex = kInvalidIndex;
    u32             gbufferNormalTexIndex = kInvalidIndex;
    u32             gbufferMetallicTexIndex = kInvalidIndex;
    u32             gbufferRoughnessTexIndex = kInvalidIndex;
    u32             gbufferEmissiveTexIndex = kInvalidIndex;
    u32             gbufferMaterialMetaTexIndex = kInvalidIndex;
    u32             depthDebugTexIndex = kInvalidIndex;
    u32             ssaoRawTexIndex = kInvalidIndex;
    u32             ssaoBlurTexIndex = kInvalidIndex;
    u32             bloomDebugTexIndex = kInvalidIndex;
    u32             bloomColorTexIndex = kInvalidIndex;
    u32             refractionSceneColorTexIndex = kInvalidIndex;
    u32             fxaaTexIndex = kInvalidIndex;
    u32             taaTexIndex = kInvalidIndex;
    u32             smaaTexIndex = kInvalidIndex;
    u32             taaHistoryColorTexIndex = kInvalidIndex;
    u32             taaHistoryDepthTexIndex = kInvalidIndex;
    u32             smaaEdgesTexIndex = kInvalidIndex;
    u32             smaaBlendTexIndex = kInvalidIndex;
    u32             selectionMaskTexIndex = kInvalidIndex;
    u32             selectionEdgeTexIndex = kInvalidIndex;
    bool            offscreenEnabled  = false;
    bool            taaHistoryValid = false;
    bool            gbufferMsaaAttachmentsInitialized = false;
    VkResolveModeFlagBits depthResolveMode = VK_RESOLVE_MODE_SAMPLE_ZERO_BIT;
    EditorSelectionRenderConfig editorSelectionConfig{};
    PickReadbackSlot selectionPickReadback[kMaxFramesInFlight]{};
    bool            selectionPickRequestPending = false;
    u32             selectionPickRequestX = 0;
    u32             selectionPickRequestY = 0;
    bool            selectionPickResultAvailable = false;
    u32             selectionPickResultObjectId = 0;
    TracyVkCtx      tracyVkCtx        = nullptr;

    struct DeferredGBufferPassContext
    {
        bool                     msaaEnabled = false;
        VkRenderingAttachmentInfo colorAttachments[6]{};
        VkRenderingAttachmentInfo depthAttachment{};
        VkRenderingInfo          renderInfo{};
    };

    bool UpdateDeferredMsaaResolveDescriptors()
    {
        if (!deferredMsaaResolveReady ||
            deferredMsaaResolveSet == VK_NULL_HANDLE ||
            viewportSampler == VK_NULL_HANDLE)
        {
            return false;
        }

        if (viewportDepthMsaa.view == VK_NULL_HANDLE ||
            gbufferNormalMsaa.view == VK_NULL_HANDLE ||
            gbufferMaterialMetaMsaa.view == VK_NULL_HANDLE)
        {
            return false;
        }

        VkDescriptorImageInfo imageInfos[3]{};
        imageInfos[0].sampler = viewportSampler;
        imageInfos[0].imageView = viewportDepthMsaa.view;
        imageInfos[0].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        imageInfos[1].sampler = viewportSampler;
        imageInfos[1].imageView = gbufferNormalMsaa.view;
        imageInfos[1].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        imageInfos[2].sampler = viewportSampler;
        imageInfos[2].imageView = gbufferMaterialMetaMsaa.view;
        imageInfos[2].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        VkWriteDescriptorSet writes[3]{};
        for (u32 i = 0; i < 3; ++i)
        {
            writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstSet = deferredMsaaResolveSet;
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[i].pImageInfo = &imageInfos[i];
        }

        vkUpdateDescriptorSets(device.Device(), 3, writes, 0, nullptr);
        lastFrameDiagnostics.descriptorSetsUpdated += 3u;
        return true;
    }

    void ResolveDeferredMsaaAttachments(VkCommandBuffer vkCmd, u32 vpW, u32 vpH)
    {
        if (!deferredMsaaResolveReady ||
            deferredMsaaResolvePipeline.pipeline == VK_NULL_HANDLE ||
            deferredMsaaResolveSet == VK_NULL_HANDLE)
        {
            return;
        }

        VkRenderingAttachmentInfo resolveAttachments[2]{};
        resolveAttachments[0].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        resolveAttachments[0].imageView = gbufferNormal.view;
        resolveAttachments[0].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        resolveAttachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        resolveAttachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        resolveAttachments[0].clearValue.color = {{ 0.5f, 0.5f, 1.0f, 1.0f }};

        resolveAttachments[1] = resolveAttachments[0];
        resolveAttachments[1].imageView = gbufferMaterialMeta.view;
        resolveAttachments[1].clearValue.color = {{ 0.0f, 0.0f, 0.0f, 0.0f }};

        VkRenderingInfo resolveInfo{};
        resolveInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
        resolveInfo.renderArea = { {0, 0}, {vpW, vpH} };
        resolveInfo.layerCount = 1;
        resolveInfo.colorAttachmentCount = 2;
        resolveInfo.pColorAttachments = resolveAttachments;

        vkCmdBeginRendering(vkCmd, &resolveInfo);

        VkViewport viewport{ 0.0f, 0.0f, static_cast<f32>(vpW), static_cast<f32>(vpH), 0.0f, 1.0f };
        VkRect2D scissor{ {0, 0}, {vpW, vpH} };
        vkCmdSetViewport(vkCmd, 0, 1, &viewport);
        vkCmdSetScissor(vkCmd, 0, 1, &scissor);
        vkCmdBindPipeline(vkCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, deferredMsaaResolvePipeline.pipeline);
        vkCmdBindDescriptorSets(
            vkCmd,
            VK_PIPELINE_BIND_POINT_GRAPHICS,
            deferredMsaaResolvePipelineLayout,
            0,
            1,
            &deferredMsaaResolveSet,
            0,
            nullptr);
        vkCmdDraw(vkCmd, 3, 1, 0, 0);
        vkCmdEndRendering(vkCmd);

        VkImageMemoryBarrier2 barriers[5]{};

        barriers[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        barriers[0].srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        barriers[0].srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        barriers[0].dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        barriers[0].dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        barriers[0].oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        barriers[0].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barriers[0].image = gbufferNormal.image;
        barriers[0].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

        barriers[1] = barriers[0];
        barriers[1].image = gbufferMaterialMeta.image;

        barriers[2].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        barriers[2].srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        barriers[2].srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        barriers[2].dstStageMask = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT;
        barriers[2].dstAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        barriers[2].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barriers[2].newLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        barriers[2].image = viewportDepthMsaa.image;
        barriers[2].subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 };

        barriers[3].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        barriers[3].srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        barriers[3].srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        barriers[3].dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        barriers[3].dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        barriers[3].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barriers[3].newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        barriers[3].image = gbufferNormalMsaa.image;
        barriers[3].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

        barriers[4] = barriers[3];
        barriers[4].image = gbufferMaterialMetaMsaa.image;

        VkDependencyInfo barrierDep{};
        barrierDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        barrierDep.imageMemoryBarrierCount = 5;
        barrierDep.pImageMemoryBarriers = barriers;
        vkCmdPipelineBarrier2(vkCmd, &barrierDep);

        gbufferNormalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        gbufferMaterialMetaLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }

    void PrepareDeferredGBufferPass(VkCommandBuffer vkCmd, u32 vpW, u32 vpH, DeferredGBufferPassContext& pass)
    {
        pass = {};
        pass.msaaEnabled = (gbufferSampleCount != VK_SAMPLE_COUNT_1_BIT);

        VkImageMemoryBarrier2 gbufferBarriers[6]{};
        VkImageMemoryBarrier2* gbufferBarrierList[6] =
        {
            &gbufferBarriers[0],
            &gbufferBarriers[1],
            &gbufferBarriers[2],
            &gbufferBarriers[3],
            &gbufferBarriers[4],
            &gbufferBarriers[5],
        };
        VkImage images[6] =
        {
            gbufferAlbedoAo.image,
            gbufferNormal.image,
            gbufferMetallic.image,
            gbufferRoughness.image,
            gbufferEmissive.image,
            gbufferMaterialMeta.image,
        };
        VkImageLayout* layouts[6] =
        {
            &gbufferAlbedoAoLayout,
            &gbufferNormalLayout,
            &gbufferMetallicLayout,
            &gbufferRoughnessLayout,
            &gbufferEmissiveLayout,
            &gbufferMaterialMetaLayout,
        };

        for (u32 i = 0; i < 6; ++i)
        {
            VkImageMemoryBarrier2& barrier = *gbufferBarrierList[i];
            barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            barrier.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            barrier.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            barrier.oldLayout = *layouts[i];
            barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            barrier.image = images[i];
            barrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            if (*layouts[i] == VK_IMAGE_LAYOUT_UNDEFINED)
            {
                barrier.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
                barrier.srcAccessMask = VK_ACCESS_2_NONE;
            }
            else
            {
                barrier.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                barrier.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            }
        }

        VkDependencyInfo gbufferPreDep{};
        gbufferPreDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        gbufferPreDep.imageMemoryBarrierCount = 6;
        gbufferPreDep.pImageMemoryBarriers = gbufferBarriers;
        vkCmdPipelineBarrier2(vkCmd, &gbufferPreDep);

        if (pass.msaaEnabled)
        {
            VkImageMemoryBarrier2 gbufferMsaaBarriers[7]{};
            VkImage gbufferMsaaImages[7] =
            {
                gbufferAlbedoAoMsaa.image,
                gbufferNormalMsaa.image,
                gbufferMetallicMsaa.image,
                gbufferRoughnessMsaa.image,
                gbufferEmissiveMsaa.image,
                gbufferMaterialMetaMsaa.image,
                viewportDepthMsaa.image
            };
            VkImageAspectFlags gbufferMsaaAspects[7] =
            {
                VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_ASPECT_DEPTH_BIT
            };

            for (u32 i = 0; i < 7; ++i)
            {
                VkImageMemoryBarrier2& barrier = gbufferMsaaBarriers[i];
                barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
                barrier.dstStageMask = (i == 6)
                    ? VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT
                    : VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                barrier.dstAccessMask = (i == 6)
                    ? VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT
                    : VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
                barrier.oldLayout = gbufferMsaaAttachmentsInitialized
                    ? ((i == 6) ? VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
                    : VK_IMAGE_LAYOUT_UNDEFINED;
                barrier.newLayout = (i == 6)
                    ? VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL
                    : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                barrier.image = gbufferMsaaImages[i];
                barrier.subresourceRange = { gbufferMsaaAspects[i], 0, 1, 0, 1 };

                if (!gbufferMsaaAttachmentsInitialized)
                {
                    barrier.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
                    barrier.srcAccessMask = VK_ACCESS_2_NONE;
                }
                else if (i == 6)
                {
                    barrier.srcStageMask = VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
                    barrier.srcAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
                }
                else
                {
                    barrier.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                    barrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
                }
            }

            VkDependencyInfo gbufferMsaaDep{};
            gbufferMsaaDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            gbufferMsaaDep.imageMemoryBarrierCount = 7;
            gbufferMsaaDep.pImageMemoryBarriers = gbufferMsaaBarriers;
            vkCmdPipelineBarrier2(vkCmd, &gbufferMsaaDep);
        }

        pass.colorAttachments[0].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        pass.colorAttachments[0].imageView = pass.msaaEnabled ? gbufferAlbedoAoMsaa.view : gbufferAlbedoAo.view;
        pass.colorAttachments[0].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        pass.colorAttachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        pass.colorAttachments[0].storeOp = pass.msaaEnabled ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
        pass.colorAttachments[0].clearValue.color = {{ 0.0f, 0.0f, 0.0f, 1.0f }};
        pass.colorAttachments[0].resolveMode = pass.msaaEnabled ? VK_RESOLVE_MODE_AVERAGE_BIT : VK_RESOLVE_MODE_NONE;
        pass.colorAttachments[0].resolveImageView = pass.msaaEnabled ? gbufferAlbedoAo.view : VK_NULL_HANDLE;
        pass.colorAttachments[0].resolveImageLayout = pass.msaaEnabled ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;

        pass.colorAttachments[1] = pass.colorAttachments[0];
        pass.colorAttachments[1].imageView = pass.msaaEnabled ? gbufferNormalMsaa.view : gbufferNormal.view;
        pass.colorAttachments[1].storeOp = pass.msaaEnabled ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_STORE;
        pass.colorAttachments[1].resolveMode = VK_RESOLVE_MODE_NONE;
        pass.colorAttachments[1].resolveImageView = VK_NULL_HANDLE;
        pass.colorAttachments[1].resolveImageLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        pass.colorAttachments[1].clearValue.color = {{ 0.5f, 0.5f, 1.0f, 1.0f }};

        pass.colorAttachments[2] = pass.colorAttachments[0];
        pass.colorAttachments[2].imageView = pass.msaaEnabled ? gbufferMetallicMsaa.view : gbufferMetallic.view;
        pass.colorAttachments[2].resolveImageView = pass.msaaEnabled ? gbufferMetallic.view : VK_NULL_HANDLE;
        pass.colorAttachments[2].clearValue.color = {{ 0.0f, 0.0f, 0.0f, 1.0f }};

        pass.colorAttachments[3] = pass.colorAttachments[0];
        pass.colorAttachments[3].imageView = pass.msaaEnabled ? gbufferRoughnessMsaa.view : gbufferRoughness.view;
        pass.colorAttachments[3].resolveImageView = pass.msaaEnabled ? gbufferRoughness.view : VK_NULL_HANDLE;
        pass.colorAttachments[3].clearValue.color = {{ 1.0f, 0.0f, 0.0f, 1.0f }};

        pass.colorAttachments[4] = pass.colorAttachments[0];
        pass.colorAttachments[4].imageView = pass.msaaEnabled ? gbufferEmissiveMsaa.view : gbufferEmissive.view;
        pass.colorAttachments[4].resolveImageView = pass.msaaEnabled ? gbufferEmissive.view : VK_NULL_HANDLE;
        pass.colorAttachments[4].clearValue.color = {{ 0.0f, 0.0f, 0.0f, 1.0f }};

        pass.colorAttachments[5] = pass.colorAttachments[0];
        pass.colorAttachments[5].imageView = pass.msaaEnabled ? gbufferMaterialMetaMsaa.view : gbufferMaterialMeta.view;
        pass.colorAttachments[5].storeOp = pass.msaaEnabled ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_STORE;
        pass.colorAttachments[5].resolveMode = VK_RESOLVE_MODE_NONE;
        pass.colorAttachments[5].resolveImageView = VK_NULL_HANDLE;
        pass.colorAttachments[5].resolveImageLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        pass.colorAttachments[5].clearValue.color = {{ 0.0f, 0.0f, 0.0f, 0.0f }};

        pass.depthAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        pass.depthAttachment.imageView = pass.msaaEnabled ? viewportDepthMsaa.view : viewportDepth.view;
        pass.depthAttachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        pass.depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        pass.depthAttachment.storeOp = pass.msaaEnabled ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_STORE;
        pass.depthAttachment.resolveMode = pass.msaaEnabled ? depthResolveMode : VK_RESOLVE_MODE_NONE;
        pass.depthAttachment.resolveImageView = pass.msaaEnabled ? viewportDepth.view : VK_NULL_HANDLE;
        pass.depthAttachment.resolveImageLayout = pass.msaaEnabled ? VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
        pass.depthAttachment.clearValue.depthStencil = { 0.0f, 0 };

        pass.renderInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
        pass.renderInfo.renderArea = { {0, 0}, {vpW, vpH} };
        pass.renderInfo.layerCount = 1;
        pass.renderInfo.colorAttachmentCount = 6;
        pass.renderInfo.pColorAttachments = pass.colorAttachments;
        pass.renderInfo.pDepthAttachment = &pass.depthAttachment;
    }

    void TransitionDeferredGBufferToLightingInputs(VkCommandBuffer vkCmd, bool msaaEnabled)
    {
        gbufferAlbedoAoLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        gbufferNormalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        gbufferMetallicLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        gbufferRoughnessLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        gbufferEmissiveLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        gbufferMaterialMetaLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        viewportDepthLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        if (msaaEnabled)
        {
            gbufferMsaaAttachmentsInitialized = true;
        }

        VkImageMemoryBarrier2 gbufferToRead[8]{};
        u32 barrierCount = 0;

        auto setupColorToRead = [&](VkImage image)
        {
            VkImageMemoryBarrier2& barrier = gbufferToRead[barrierCount++];
            barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            barrier.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            barrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            barrier.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            barrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            barrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            barrier.image = image;
            barrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        };

        auto setupDepthToRead = [&](VkImage image)
        {
            VkImageMemoryBarrier2& barrier = gbufferToRead[barrierCount++];
            barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            barrier.srcStageMask = VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
            barrier.srcAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
            barrier.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            barrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            barrier.oldLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            barrier.image = image;
            barrier.subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 };
        };

        setupColorToRead(gbufferAlbedoAo.image);
        setupColorToRead(gbufferMetallic.image);
        setupColorToRead(gbufferRoughness.image);
        setupColorToRead(gbufferEmissive.image);

        if (msaaEnabled)
        {
            setupColorToRead(gbufferNormalMsaa.image);
            setupColorToRead(gbufferMaterialMetaMsaa.image);
            setupDepthToRead(viewportDepthMsaa.image);
        }
        else
        {
            setupColorToRead(gbufferNormal.image);
            setupColorToRead(gbufferMaterialMeta.image);
        }

        setupDepthToRead(viewportDepth.image);

        VkDependencyInfo gbufferToReadDep{};
        gbufferToReadDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        gbufferToReadDep.imageMemoryBarrierCount = barrierCount;
        gbufferToReadDep.pImageMemoryBarriers = gbufferToRead;
        vkCmdPipelineBarrier2(vkCmd, &gbufferToReadDep);

        gbufferAlbedoAoLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        gbufferMetallicLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        gbufferRoughnessLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        gbufferEmissiveLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        viewportDepthLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        if (!msaaEnabled)
        {
            gbufferNormalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            gbufferMaterialMetaLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }
    }

    void RetireBuffer(u32 frameIndex, VulkanBuffer& buffer)
    {
        if (buffer.buffer == VK_NULL_HANDLE)
        {
            return;
        }

        GEN_ASSERT(frameIndex < kMaxFramesInFlight, "Frame index out of range");
        auto& queue = retireQueues[frameIndex];
        GEN_ASSERT(queue.retiredBufferCount < FrameRetireQueue::kMaxRetiredBuffers,
            "Per-frame retired buffer queue exceeded");

        queue.retiredBuffers[queue.retiredBufferCount++] = buffer;
        buffer = {};
    }

    void RetireImage(u32 frameIndex, VulkanImage& image)
    {
        if (image.image == VK_NULL_HANDLE)
        {
            return;
        }

        GEN_ASSERT(frameIndex < kMaxFramesInFlight, "Frame index out of range");
        auto& queue = retireQueues[frameIndex];
        GEN_ASSERT(queue.retiredImageCount < FrameRetireQueue::kMaxRetiredImages,
            "Per-frame retired image queue exceeded");

        queue.retiredImages[queue.retiredImageCount++] = image;
        image = {};
    }

    void RetireTextureSlot(u32 frameIndex, u32& textureSlot)
    {
        if (textureSlot == kInvalidIndex)
        {
            return;
        }

        GEN_ASSERT(frameIndex < kMaxFramesInFlight, "Frame index out of range");
        auto& queue = retireQueues[frameIndex];
        GEN_ASSERT(queue.retiredTextureSlotCount < FrameRetireQueue::kMaxRetiredTextureSlots,
            "Per-frame retired texture-slot queue exceeded");

        queue.retiredTextureSlots[queue.retiredTextureSlotCount++] = textureSlot;
        textureSlot = kInvalidIndex;
    }

    void FlushRetireQueue(u32 frameIndex)
    {
        GEN_ASSERT(frameIndex < kMaxFramesInFlight, "Frame index out of range");
        auto& queue = retireQueues[frameIndex];

        lastFrameDiagnostics.deletionQueueSize =
            queue.retiredTextureSlotCount + queue.retiredImageCount + queue.retiredBufferCount;
        lastFrameDiagnostics.buffersDestroyed = queue.retiredBufferCount;
        lastFrameDiagnostics.texturesDestroyed = queue.retiredImageCount;

        for (u32 i = 0; i < queue.retiredTextureSlotCount; ++i)
        {
            const u32 textureSlot = queue.retiredTextureSlots[i];
            if (textureSlot != kInvalidIndex)
            {
                bindless.UnregisterTexture(textureSlot);
            }
        }
        queue.retiredTextureSlotCount = 0;

        for (u32 i = 0; i < queue.retiredImageCount; ++i)
        {
            if (queue.retiredImages[i].image != VK_NULL_HANDLE)
            {
                memory.DestroyImage(queue.retiredImages[i]);
            }
        }
        queue.retiredImageCount = 0;

        for (u32 i = 0; i < queue.retiredBufferCount; ++i)
        {
            if (queue.retiredBuffers[i].buffer != VK_NULL_HANDLE)
            {
                memory.DestroyBuffer(queue.retiredBuffers[i]);
            }
        }
        queue.retiredBufferCount = 0;
    }

    void WarnQueueWaitIdleDuringFrame(const char* reason)
    {
        if (!frameRenderingActive || queueWaitIdleWarningEmitted)
        {
            return;
        }

        queueWaitIdleWarningEmitted = true;
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "vkQueueWaitIdle called during active frame rendering (%s)",
            reason != nullptr ? reason : "unknown");
    }

    void WarnDeviceWaitIdleDuringFrame(const char* reason)
    {
        if (!frameRenderingActive || deviceWaitIdleWarningEmitted)
        {
            return;
        }

        deviceWaitIdleWarningEmitted = true;
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "vkDeviceWaitIdle called during active frame rendering (%s)",
            reason != nullptr ? reason : "unknown");
    }

    struct OwnedBindlessTextureBinding
    {
        const char*   debugName = nullptr;
        u32*          textureSlot = nullptr;
        VkImageView   imageView = VK_NULL_HANDLE;
        VkSampler     sampler = VK_NULL_HANDLE;
        VkImageLayout imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    };

    [[nodiscard]] bool RegisterOrUpdateBindlessTextureSlot(
        u32& textureSlot,
        VkImageView imageView,
        VkSampler sampler,
        VkImageLayout imageLayout,
        const char* debugName);

    [[nodiscard]] bool RegisterOrUpdateBindlessTextureSlots(
        const OwnedBindlessTextureBinding* bindings,
        u32 count);

    [[nodiscard]] bool ReplaceBindlessTextureSlotLive(
        u32 frameIndex,
        u32& textureSlot,
        VkImageView imageView,
        VkSampler sampler,
        VkImageLayout imageLayout,
        const char* debugName);

    void RefreshOwnedBindlessTextureSlotsForCurrentLayouts();

    void ReleaseBindlessTextureSlot(u32& textureSlot);
    void ReleaseBindlessTextureSlots(u32* const* textureSlots, u32 count);
    void DestroyOffscreenViewportResources(bool releaseBindlessSlots);
};

bool Renderer::Impl::RegisterOrUpdateBindlessTextureSlot(
    u32& textureSlot,
    VkImageView imageView,
    VkSampler sampler,
    VkImageLayout imageLayout,
    const char* debugName)
{
    if (imageView == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "[Bindless] Cannot bind texture slot for %s: image view is null",
            debugName != nullptr ? debugName : "unnamed texture");
        return false;
    }

    if (textureSlot != kInvalidIndex)
    {
        bindless.UpdateTexture(textureSlot, imageView, sampler, imageLayout);
        return true;
    }

    textureSlot = bindless.RegisterTexture(imageView, sampler, imageLayout);
    if (textureSlot == kInvalidIndex)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "[Bindless] Failed to allocate texture slot for %s",
            debugName != nullptr ? debugName : "unnamed texture");
        return false;
    }

    return true;
}

bool Renderer::Impl::RegisterOrUpdateBindlessTextureSlots(
    const OwnedBindlessTextureBinding* bindings,
    u32 count)
{
    GEN_ASSERT(bindings != nullptr, "Bindings must be valid");

    for (u32 i = 0; i < count; ++i)
    {
        GEN_ASSERT(bindings[i].textureSlot != nullptr, "Texture slot pointer must be valid");
        if (!RegisterOrUpdateBindlessTextureSlot(
                *bindings[i].textureSlot,
                bindings[i].imageView,
                bindings[i].sampler,
                bindings[i].imageLayout,
                bindings[i].debugName))
        {
            return false;
        }
    }

    return true;
}

void Renderer::Impl::RefreshOwnedBindlessTextureSlotsForCurrentLayouts()
{
    if (!bindlessReady || testTexture.view == VK_NULL_HANDLE)
    {
        return;
    }

    const auto updateBinding = [this](
        const char* debugName,
        u32& textureSlot,
        VkImageView imageView,
        VkSampler sampler,
        VkImageLayout currentLayout)
    {
        if (currentLayout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
        {
            if (textureSlot == kInvalidIndex)
            {
                const bool fallbackUpdated = RegisterOrUpdateBindlessTextureSlot(
                    textureSlot,
                    testTexture.view,
                    bindless.DefaultSampler(),
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    debugName);
                (void)fallbackUpdated;
            }
            return;
        }

        const bool updated = RegisterOrUpdateBindlessTextureSlot(
            textureSlot,
            imageView,
            sampler,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            debugName);
        (void)updated;
    };

    updateBinding("viewportColor", viewportColorTexIndex, viewportColor.view, viewportSampler, viewportColorLayout);
    updateBinding("viewportDepth", viewportDepthTexIndex, viewportDepth.view, viewportSampler, viewportDepthLayout);
    updateBinding("gbufferAlbedoAo", gbufferAlbedoAoTexIndex, gbufferAlbedoAo.view, viewportSampler, gbufferAlbedoAoLayout);
    updateBinding("gbufferNormal", gbufferNormalTexIndex, gbufferNormal.view, viewportSampler, gbufferNormalLayout);
    updateBinding("gbufferMetallic", gbufferMetallicTexIndex, gbufferMetallic.view, viewportSampler, gbufferMetallicLayout);
    updateBinding("gbufferRoughness", gbufferRoughnessTexIndex, gbufferRoughness.view, viewportSampler, gbufferRoughnessLayout);
    updateBinding("gbufferEmissive", gbufferEmissiveTexIndex, gbufferEmissive.view, viewportSampler, gbufferEmissiveLayout);
    updateBinding("gbufferMaterialMeta", gbufferMaterialMetaTexIndex, gbufferMaterialMeta.view, viewportSampler, gbufferMaterialMetaLayout);
    updateBinding("depthDebug", depthDebugTexIndex, depthDebug.view, viewportSampler, depthDebugLayout);
    updateBinding("ssaoRaw", ssaoRawTexIndex, ssaoRaw.view, viewportSampler, ssaoRawLayout);
    updateBinding("ssaoBlur", ssaoBlurTexIndex, ssaoBlur.view, viewportSampler, ssaoBlurLayout);
    updateBinding("bloomDebug", bloomDebugTexIndex, bloomDebug.view, viewportSampler, bloomDebugLayout);
    updateBinding("bloomColor", bloomColorTexIndex, bloomColor.view, viewportSampler, bloomColorLayout);
    updateBinding("refractionSceneColor", refractionSceneColorTexIndex, refractionSceneColor.view, viewportSampler, refractionSceneColorLayout);
    updateBinding("fxaaColor", fxaaTexIndex, fxaaColor.view, viewportSampler, fxaaColorLayout);
    updateBinding("taaColor", taaTexIndex, taaColor.view, viewportSampler, taaColorLayout);
    updateBinding("smaaColor", smaaTexIndex, smaaColor.view, viewportSampler, smaaColorLayout);
    updateBinding("taaHistoryColor", taaHistoryColorTexIndex, taaHistoryColor.view, viewportSampler, taaHistoryColorLayout);
    updateBinding("taaHistoryDepth", taaHistoryDepthTexIndex, taaHistoryDepth.view, viewportSampler, taaHistoryDepthLayout);
    updateBinding("smaaEdges", smaaEdgesTexIndex, smaaEdges.view, viewportSampler, smaaEdgesLayout);
    updateBinding("smaaBlend", smaaBlendTexIndex, smaaBlend.view, viewportSampler, smaaBlendLayout);
    updateBinding("selectionMask", selectionMaskTexIndex, selectionMask.view, viewportSampler, selectionMaskLayout);
    updateBinding("selectionEdge", selectionEdgeTexIndex, selectionEdge.view, viewportSampler, selectionEdgeLayout);
}

bool Renderer::Impl::ReplaceBindlessTextureSlotLive(
    u32 frameIndex,
    u32& textureSlot,
    VkImageView imageView,
    VkSampler sampler,
    VkImageLayout imageLayout,
    const char* debugName)
{
    if (imageView == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "[Bindless] Cannot live-replace texture slot for %s: image view is null",
            debugName != nullptr ? debugName : "unnamed texture");
        return false;
    }

    const u32 newTextureSlot = bindless.RegisterTexture(imageView, sampler, imageLayout);
    if (newTextureSlot == kInvalidIndex)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "[Bindless] Failed to allocate replacement texture slot for %s",
            debugName != nullptr ? debugName : "unnamed texture");
        return false;
    }

    if (textureSlot != kInvalidIndex)
    {
        u32 retiredSlot = textureSlot;
        RetireTextureSlot(frameIndex, retiredSlot);
    }

    textureSlot = newTextureSlot;
    return true;
}

void Renderer::Impl::ReleaseBindlessTextureSlot(u32& textureSlot)
{
    if (textureSlot == kInvalidIndex)
    {
        return;
    }

    bindless.UnregisterTexture(textureSlot);
    textureSlot = kInvalidIndex;
}

void Renderer::Impl::ReleaseBindlessTextureSlots(u32* const* textureSlots, u32 count)
{
    GEN_ASSERT(textureSlots != nullptr, "Texture slot list must be valid");

    for (u32 i = 0; i < count; ++i)
    {
        GEN_ASSERT(textureSlots[i] != nullptr, "Texture slot pointer must be valid");
        ReleaseBindlessTextureSlot(*textureSlots[i]);
    }
}

void Renderer::Impl::DestroyOffscreenViewportResources(bool releaseBindlessSlots)
{
    if (!offscreenEnabled)
    {
        return;
    }

    if (viewportImGuiDesc != VK_NULL_HANDLE)
    {
        ImGui_ImplVulkan_RemoveTexture(viewportImGuiDesc);
        viewportImGuiDesc = VK_NULL_HANDLE;
    }
    if (selectionPickImGuiDesc != VK_NULL_HANDLE)
    {
        ImGui_ImplVulkan_RemoveTexture(selectionPickImGuiDesc);
        selectionPickImGuiDesc = VK_NULL_HANDLE;
    }
    if (selectionMaskImGuiDesc != VK_NULL_HANDLE)
    {
        ImGui_ImplVulkan_RemoveTexture(selectionMaskImGuiDesc);
        selectionMaskImGuiDesc = VK_NULL_HANDLE;
    }
    if (gbufferAlbedoAoImGuiDesc != VK_NULL_HANDLE)
    {
        ImGui_ImplVulkan_RemoveTexture(gbufferAlbedoAoImGuiDesc);
        gbufferAlbedoAoImGuiDesc = VK_NULL_HANDLE;
    }
    if (gbufferNormalImGuiDesc != VK_NULL_HANDLE)
    {
        ImGui_ImplVulkan_RemoveTexture(gbufferNormalImGuiDesc);
        gbufferNormalImGuiDesc = VK_NULL_HANDLE;
    }
    if (gbufferMetallicImGuiDesc != VK_NULL_HANDLE)
    {
        ImGui_ImplVulkan_RemoveTexture(gbufferMetallicImGuiDesc);
        gbufferMetallicImGuiDesc = VK_NULL_HANDLE;
    }
    if (gbufferRoughnessImGuiDesc != VK_NULL_HANDLE)
    {
        ImGui_ImplVulkan_RemoveTexture(gbufferRoughnessImGuiDesc);
        gbufferRoughnessImGuiDesc = VK_NULL_HANDLE;
    }
    if (gbufferEmissiveImGuiDesc != VK_NULL_HANDLE)
    {
        ImGui_ImplVulkan_RemoveTexture(gbufferEmissiveImGuiDesc);
        gbufferEmissiveImGuiDesc = VK_NULL_HANDLE;
    }
    if (depthDebugImGuiDesc != VK_NULL_HANDLE)
    {
        ImGui_ImplVulkan_RemoveTexture(depthDebugImGuiDesc);
        depthDebugImGuiDesc = VK_NULL_HANDLE;
    }
    if (ssaoRawImGuiDesc != VK_NULL_HANDLE)
    {
        ImGui_ImplVulkan_RemoveTexture(ssaoRawImGuiDesc);
        ssaoRawImGuiDesc = VK_NULL_HANDLE;
    }
    if (ssaoBlurImGuiDesc != VK_NULL_HANDLE)
    {
        ImGui_ImplVulkan_RemoveTexture(ssaoBlurImGuiDesc);
        ssaoBlurImGuiDesc = VK_NULL_HANDLE;
    }
    if (bloomDebugImGuiDesc != VK_NULL_HANDLE)
    {
        ImGui_ImplVulkan_RemoveTexture(bloomDebugImGuiDesc);
        bloomDebugImGuiDesc = VK_NULL_HANDLE;
    }
    if (bloomColorImGuiDesc != VK_NULL_HANDLE)
    {
        ImGui_ImplVulkan_RemoveTexture(bloomColorImGuiDesc);
        bloomColorImGuiDesc = VK_NULL_HANDLE;
    }
    if (tonemapImGuiDesc != VK_NULL_HANDLE)
    {
        ImGui_ImplVulkan_RemoveTexture(tonemapImGuiDesc);
        tonemapImGuiDesc = VK_NULL_HANDLE;
    }
    if (fxaaImGuiDesc != VK_NULL_HANDLE)
    {
        ImGui_ImplVulkan_RemoveTexture(fxaaImGuiDesc);
        fxaaImGuiDesc = VK_NULL_HANDLE;
    }
    if (taaImGuiDesc != VK_NULL_HANDLE)
    {
        ImGui_ImplVulkan_RemoveTexture(taaImGuiDesc);
        taaImGuiDesc = VK_NULL_HANDLE;
    }
    if (smaaImGuiDesc != VK_NULL_HANDLE)
    {
        ImGui_ImplVulkan_RemoveTexture(smaaImGuiDesc);
        smaaImGuiDesc = VK_NULL_HANDLE;
    }
    if (selectionEdgeImGuiDesc != VK_NULL_HANDLE)
    {
        ImGui_ImplVulkan_RemoveTexture(selectionEdgeImGuiDesc);
        selectionEdgeImGuiDesc = VK_NULL_HANDLE;
    }
    if (viewportDepthImGuiDesc != VK_NULL_HANDLE)
    {
        ImGui_ImplVulkan_RemoveTexture(viewportDepthImGuiDesc);
        viewportDepthImGuiDesc = VK_NULL_HANDLE;
    }

    if (viewportSampler != VK_NULL_HANDLE)
    {
        vkDestroySampler(device.Device(), viewportSampler, nullptr);
        viewportSampler = VK_NULL_HANDLE;
    }

    if (releaseBindlessSlots)
    {
        u32* textureSlots[] =
        {
            &selectionMaskTexIndex,
            &gbufferAlbedoAoTexIndex,
            &gbufferNormalTexIndex,
            &gbufferMetallicTexIndex,
            &gbufferRoughnessTexIndex,
            &gbufferEmissiveTexIndex,
            &gbufferMaterialMetaTexIndex,
            &viewportDepthTexIndex,
            &depthDebugTexIndex,
            &ssaoRawTexIndex,
            &ssaoBlurTexIndex,
            &bloomDebugTexIndex,
            &bloomColorTexIndex,
            &refractionSceneColorTexIndex,
            &fxaaTexIndex,
            &taaTexIndex,
            &smaaTexIndex,
            &taaHistoryColorTexIndex,
            &taaHistoryDepthTexIndex,
            &smaaEdgesTexIndex,
            &smaaBlendTexIndex,
            &viewportColorTexIndex,
            &selectionEdgeTexIndex,
        };

        ReleaseBindlessTextureSlots(textureSlots, static_cast<u32>(sizeof(textureSlots) / sizeof(textureSlots[0])));
    }

    memory.DestroyImage(viewportColor);
    memory.DestroyImage(refractionSceneColor);
    memory.DestroyImage(viewportDepth);
    memory.DestroyImage(viewportDepthMsaa);
    memory.DestroyImage(gbufferAlbedoAo);
    memory.DestroyImage(gbufferAlbedoAoMsaa);
    memory.DestroyImage(gbufferNormal);
    memory.DestroyImage(gbufferNormalMsaa);
    memory.DestroyImage(gbufferMetallic);
    memory.DestroyImage(gbufferMetallicMsaa);
    memory.DestroyImage(gbufferRoughness);
    memory.DestroyImage(gbufferRoughnessMsaa);
    memory.DestroyImage(gbufferEmissive);
    memory.DestroyImage(gbufferEmissiveMsaa);
    memory.DestroyImage(gbufferMaterialMeta);
    memory.DestroyImage(gbufferMaterialMetaMsaa);
    memory.DestroyImage(depthDebug);
    memory.DestroyImage(ssaoRaw);
    memory.DestroyImage(ssaoBlur);
    memory.DestroyImage(bloomDebug);
    memory.DestroyImage(bloomColor);
    memory.DestroyImage(tonemapColor);
    memory.DestroyImage(taaColor);
    memory.DestroyImage(taaHistoryColor);
    memory.DestroyImage(taaHistoryDepth);
    memory.DestroyImage(smaaEdges);
    memory.DestroyImage(smaaBlend);
    memory.DestroyImage(fxaaColor);
    memory.DestroyImage(smaaColor);
    memory.DestroyImage(selectionPickColor);
    memory.DestroyImage(selectionPickDepth);
    memory.DestroyImage(selectionMask);
    memory.DestroyImage(selectionEdge);
    viewportColor = {};
    viewportDepth = {};
    viewportDepthMsaa = {};
    gbufferAlbedoAo = {};
    gbufferAlbedoAoMsaa = {};
    gbufferNormal = {};
    gbufferNormalMsaa = {};
    gbufferMetallic = {};
    gbufferMetallicMsaa = {};
    gbufferRoughness = {};
    gbufferRoughnessMsaa = {};
    gbufferEmissive = {};
    gbufferEmissiveMsaa = {};
    gbufferMaterialMeta = {};
    gbufferMaterialMetaMsaa = {};
    depthDebug = {};
    ssaoRaw = {};
    ssaoBlur = {};
    bloomDebug = {};
    bloomColor = {};
    refractionSceneColor = {};
    taaColor = {};
    taaHistoryColor = {};
    taaHistoryDepth = {};
    smaaEdges = {};
    smaaBlend = {};
    fxaaColor = {};
    smaaColor = {};
    selectionPickColor = {};
    selectionPickDepth = {};
    selectionMask = {};
    selectionEdge = {};
    viewportDepthLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    gbufferAlbedoAoLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    gbufferNormalLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    gbufferMetallicLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    gbufferRoughnessLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    gbufferEmissiveLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    gbufferMaterialMetaLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    depthDebugLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    ssaoRawLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    ssaoBlurLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    bloomDebugLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    bloomColorLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    refractionSceneColorLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    tonemapColorLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    taaColorLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    taaHistoryColorLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    taaHistoryDepthLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    smaaEdgesLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    smaaBlendLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    fxaaColorLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    smaaColorLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    viewportColorLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    selectionPickColorLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    selectionPickDepthLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    selectionMaskLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    selectionEdgeLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    for (u32 frameIndex = 0; frameIndex < kMaxFramesInFlight; ++frameIndex)
    {
        if (selectionPickReadback[frameIndex].buffer.buffer != VK_NULL_HANDLE)
        {
            memory.DestroyBuffer(selectionPickReadback[frameIndex].buffer);
        }
        selectionPickReadback[frameIndex] = {};
    }

    selectionPickRequestPending = false;
    selectionPickResultAvailable = false;
    selectionPickResultObjectId = 0;
    taaHistoryValid = false;
    gbufferMsaaAttachmentsInitialized = false;

    offscreenEnabled = false;
    viewportWidth = 0;
    viewportHeight = 0;
    ssaoWidth = 0;
    ssaoHeight = 0;
    selectionPickWidth = 0;
    selectionPickHeight = 0;
}

// ── Renderer Lifecycle ──────────────────────────────────────────────────────

template <typename TGrassRenderBatch>
[[nodiscard]] bool HasProceduralGrassDispatchPayload(const TGrassRenderBatch& batch)
{
    return !batch.gpuPayload.dispatchChunks.empty()
        && batch.gpuPayload.maxGeneratedInstances > 0u;
}

template <typename TGrassRenderBatch>
[[nodiscard]] bool HasLiveGrassSubmissionPayload(const TGrassRenderBatch& batch)
{
    if (batch.gpuProcedural)
    {
        return HasProceduralGrassDispatchPayload(batch);
    }

    return batch.instanceCount > 0u && !batch.instances.empty();
}

template <typename TGrassRenderBatch>
[[nodiscard]] bool HasProceduralGrassDrawResources(const TGrassRenderBatch& batch)
{
    return batch.gpuComputeSet != VK_NULL_HANDLE
        && batch.gpuTileDispatchBuffer.buffer != VK_NULL_HANDLE
        && batch.gpuTypeBuffer.buffer != VK_NULL_HANDLE
        && batch.gpuCounterBuffer.buffer != VK_NULL_HANDLE
        && batch.gpuIndirectBuffer.buffer != VK_NULL_HANDLE
        && batch.instanceBuffer.buffer != VK_NULL_HANDLE;
}

Renderer::~Renderer()
{
    Shutdown();
}

bool Renderer::Initialize(const RendererDesc& desc)
{
    GEN_ASSERT(desc.window != nullptr, "Renderer requires a valid window");
    GEN_ASSERT(!m_isInitialized, "Renderer already initialized");
    ZoneScoped;

    m_width  = desc.width;
    m_height = desc.height;

    m_impl = new Impl(); // System-level RAII at init — allowed per R-MEM-07
    m_impl->window = desc.window;

    // Initialize subsystems in dependency order
    if (!m_impl->device.Initialize(desc.window))
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to initialize Vulkan device");
        Shutdown();
        return false;
    }

    {
        VkPhysicalDeviceDepthStencilResolveProperties dsResolveProps{};
        dsResolveProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_STENCIL_RESOLVE_PROPERTIES;

        VkPhysicalDeviceProperties2 props2{};
        props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        props2.pNext = &dsResolveProps;

        vkGetPhysicalDeviceProperties2(m_impl->device.PhysicalDevice(), &props2);

        const bool supportsMinDepthResolve =
            (dsResolveProps.supportedDepthResolveModes & VK_RESOLVE_MODE_MIN_BIT) != 0;
        m_impl->depthResolveMode = supportsMinDepthResolve
            ? VK_RESOLVE_MODE_MIN_BIT
            : VK_RESOLVE_MODE_SAMPLE_ZERO_BIT;
    }

    if (!m_impl->swapchain.Initialize(&m_impl->device, desc.width, desc.height))
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to initialize swapchain");
        Shutdown();
        return false;
    }

    if (!m_impl->sync.Initialize(&m_impl->device))
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to initialize sync objects");
        Shutdown();
        return false;
    }

    if (!m_impl->commands.Initialize(&m_impl->device))
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to initialize command system");
        Shutdown();
        return false;
    }

    {
        VkCommandPoolCreateInfo poolInfo{};
        poolInfo.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolInfo.queueFamilyIndex = m_impl->device.QueueFamilies().graphicsFamily;
        poolInfo.flags            =
            VK_COMMAND_POOL_CREATE_TRANSIENT_BIT |
            VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;

        if (vkCreateCommandPool(
                m_impl->device.Device(),
                &poolInfo,
                nullptr,
                &m_impl->uploadCommandPool) != VK_SUCCESS)
        {
            GEN_LOG_ERROR(Core::Log::Category::Renderer,
                "Failed to create upload command pool");
            Shutdown();
            return false;
        }
    }

    if (!m_impl->memory.Initialize(&m_impl->device))
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to initialize memory system");
        Shutdown();
        return false;
    }

    if (!m_impl->shader.Initialize(&m_impl->device))
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to initialize shader system");
        Shutdown();
        return false;
    }

    if (!m_impl->pipeline.Initialize(&m_impl->device, &m_impl->shader))
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to initialize pipeline system");
        Shutdown();
        return false;
    }

    if (!m_impl->bindless.Initialize(&m_impl->device, &m_impl->memory))
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to initialize bindless system");
        Shutdown();
        return false;
    }

    if (!m_impl->frameGraph.Initialize(
            static_cast<void*>(&m_impl->device),
            static_cast<void*>(&m_impl->memory),
            static_cast<void*>(&m_impl->swapchain)))
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to initialize frame graph");
        Shutdown();
        return false;
    }

    {
        vkResetCommandPool(m_impl->device.Device(), m_impl->uploadCommandPool, 0);

        VkCommandBufferAllocateInfo allocInfo{};
        allocInfo.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocInfo.commandPool        = m_impl->uploadCommandPool;
        allocInfo.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocInfo.commandBufferCount = 1;

        VkCommandBuffer tracyInitCmd = VK_NULL_HANDLE;
        if (vkAllocateCommandBuffers(m_impl->device.Device(), &allocInfo, &tracyInitCmd) == VK_SUCCESS)
        {
            m_impl->tracyVkCtx = TracyVkContext(
                m_impl->device.PhysicalDevice(),
                m_impl->device.Device(),
                m_impl->device.GraphicsQueue(),
                tracyInitCmd);

            m_impl->WarnQueueWaitIdleDuringFrame("Initialize/TracyVkContext");
            vkQueueWaitIdle(m_impl->device.GraphicsQueue());

            vkFreeCommandBuffers(m_impl->device.Device(), m_impl->uploadCommandPool, 1, &tracyInitCmd);
        }
    }

    m_isInitialized = true;
    m_currentFrame  = 0;
    m_impl->statsStartTime = std::chrono::steady_clock::now();
    {
        const MonitorRefreshInfo monitorInfo = FindActiveWindowMonitor(m_impl->window);
        m_impl->activeMonitor = monitorInfo.monitor;
        m_impl->activeMonitorRefreshHz = monitorInfo.refreshHz;
        m_impl->activeNativeMonitorId = monitorInfo.nativeMonitorId;
    }

    {
        const f32 timestampPeriodNs = m_impl->device.DeviceProperties().limits.timestampPeriod;
        if (!Runtime::ProfilerManager::Get().InitializeGPU(
                m_impl->device.Device(),
                kMaxFramesInFlight,
                timestampPeriodNs,
                128))
        {
            GEN_LOG_WARN(Core::Log::Category::Renderer,
                "Profiler GPU timestamps unavailable; CPU profiling remains active");
        }
    }

    // Set up the hardcoded triangle for Phase 7 demonstration
    if (!SetupTriangle())
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "Failed to set up triangle — will render clear screen only");
    }

    // Set up the bindless textured quad for Phase 8 demonstration
    if (!SetupBindlessDemo())
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "Failed to set up bindless quad — Phase 7 triangle will still render");
    }

    // Set up shadow mapping (Phase 15 — CSM debug/fallback only, not active by default)
    if (!SetupShadowMapping())
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "Failed to set up shadow mapping — CSM debug fallback unavailable");
    }

    // Set up ray-traced shadows (Phase 15-RT — PRIMARY shadow system)
    SetupRTShadows();

    GEN_LOG_INFO(Core::Log::Category::Renderer,
        "Renderer initialized successfully (%ux%u)", desc.width, desc.height);

    return true;
}

void Renderer::Shutdown()
{
    if (m_impl != nullptr)
    {
        m_impl->device.WaitIdle();
        for (u32 frameIndex = 0; frameIndex < kMaxFramesInFlight; ++frameIndex)
        {
            m_impl->FlushRetireQueue(frameIndex);
        }
        Runtime::ProfilerManager::Get().ShutdownGPU();

        if (m_impl->tracyVkCtx != nullptr)
        {
            TracyVkDestroy(m_impl->tracyVkCtx);
            m_impl->tracyVkCtx = nullptr;
        }

        ShutdownOffscreenViewport();

        // Teardown ImGui before Vulkan subsystems
        ShutdownImGui();

        // Teardown triangle resources before subsystems
        TeardownTriangle();

        // Teardown bindless resources before subsystems
        TeardownBindlessDemo();

        // Teardown ray-traced shadow resources (PRIMARY shadow system)
        TeardownRTShadows();

        // Teardown shadow mapping resources (CSM debug/fallback)
        TeardownShadowMapping();

        // Teardown scene mesh cache resources before memory shutdown.
        for (u32 i = 0; i < m_impl->sceneMeshCacheCount; ++i)
        {
            auto& entry = m_impl->sceneMeshCache[i];
            if (!entry.valid)
            {
                continue;
            }
            if (entry.indexBuffer.buffer != VK_NULL_HANDLE && !entry.usesSharedIndexBuffer)
            {
                m_impl->memory.DestroyBuffer(entry.indexBuffer);
            }
            if (entry.vertexBuffer.buffer != VK_NULL_HANDLE)
            {
                m_impl->memory.DestroyBuffer(entry.vertexBuffer);
            }
            entry.valid = false;
        }
        m_impl->sceneMeshCacheCount = 0;
        for (u32 i = 0; i < m_impl->sharedIndexBufferCacheCount; ++i)
        {
            auto& sharedEntry = m_impl->sharedIndexBufferCache[i];
            if (!sharedEntry.valid)
            {
                continue;
            }
            if (sharedEntry.indexBuffer.buffer != VK_NULL_HANDLE)
            {
                m_impl->memory.DestroyBuffer(sharedEntry.indexBuffer);
            }
            sharedEntry = {};
        }
        m_impl->sharedIndexBufferCacheMap.clear();
        m_impl->sharedIndexBufferCacheCount = 0;
        m_impl->sceneDrawCount = 0;
        for (auto& [batchKey, batch] : m_impl->foliageHismBatchCache)
        {
            (void)batchKey;
            if (batch.instanceBuffer.buffer != VK_NULL_HANDLE)
            {
                m_impl->memory.DestroyBuffer(batch.instanceBuffer);
            }
        }
        m_impl->foliageHismBatchCache.clear();
        m_impl->submittedFoliageHismBatchKeys.clear();

        for (u32 frameIndex = 0; frameIndex < kMaxFramesInFlight; ++frameIndex)
        {
            if (m_impl->sceneIndirectBuffers[frameIndex].buffer != VK_NULL_HANDLE)
            {
                m_impl->memory.DestroyBuffer(m_impl->sceneIndirectBuffers[frameIndex]);
            }
        }

        // Shutdown in reverse init order
        m_impl->frameGraph.Shutdown();
        m_impl->bindless.Shutdown();
        m_impl->pipeline.Shutdown();
        m_impl->shader.Shutdown();
        m_impl->memory.Shutdown();

        if (m_impl->uploadCommandPool != VK_NULL_HANDLE)
        {
            vkDestroyCommandPool(m_impl->device.Device(), m_impl->uploadCommandPool, nullptr);
            m_impl->uploadCommandPool = VK_NULL_HANDLE;
        }

        m_impl->commands.Shutdown();
        m_impl->sync.Shutdown();
        m_impl->swapchain.Shutdown();
        m_impl->device.Shutdown();

        delete m_impl;
        m_impl = nullptr;
    }

    m_isInitialized = false;
}

// ── Frame Rendering ─────────────────────────────────────────────────────────

bool Renderer::BeginFrame()
{
    GEN_ASSERT(m_isInitialized, "Renderer not initialized");
    ZoneScoped;
    const auto beginFrameStart = std::chrono::high_resolution_clock::now();
    m_impl->frameRenderingActive = false;
    m_impl->retireFrameIndex = m_currentFrame;
    m_impl->queueWaitIdleWarningEmitted = false;
    m_impl->deviceWaitIdleWarningEmitted = false;

    using Clock = std::chrono::high_resolution_clock;

    auto durationMs = [](const Clock::time_point& start, const Clock::time_point& end) -> double
    {
        return std::chrono::duration<double, std::milli>(end - start).count();
    };

    auto& sync      = m_impl->sync;
    auto& swapchain = m_impl->swapchain;
    auto& commands  = m_impl->commands;

    ++m_impl->beginFrameAttempts;

    if (m_impl->monitorSwitchCooldownFrames > 0u)
    {
        --m_impl->monitorSwitchCooldownFrames;
    }

    const MonitorRefreshInfo monitorInfo = FindActiveWindowMonitor(m_impl->window);
    const bool hasValidRefresh = monitorInfo.refreshHz > 1.0f;
#if defined(GEN_PLATFORM_WINDOWS)
    const bool nativeMonitorChanged =
        (monitorInfo.nativeMonitorId != 0u) &&
        (m_impl->activeNativeMonitorId != 0u) &&
        (monitorInfo.nativeMonitorId != m_impl->activeNativeMonitorId);
#else
    const bool nativeMonitorChanged = false;
#endif
    const bool monitorChanged =
        (monitorInfo.monitor != nullptr) &&
        (m_impl->activeMonitor != nullptr) &&
        (monitorInfo.monitor != m_impl->activeMonitor);
    const bool refreshChanged =
        hasValidRefresh &&
        (m_impl->activeMonitorRefreshHz > 0.0f) &&
        (std::fabs(monitorInfo.refreshHz - m_impl->activeMonitorRefreshHz) > 0.5f);

    if (monitorInfo.monitor != nullptr)
    {
        m_impl->activeMonitor = monitorInfo.monitor;
    }
    if (monitorInfo.nativeMonitorId != 0u)
    {
        m_impl->activeNativeMonitorId = monitorInfo.nativeMonitorId;
    }
    if (hasValidRefresh)
    {
        m_impl->activeMonitorRefreshHz = monitorInfo.refreshHz;
    }

    if ((nativeMonitorChanged || monitorChanged || refreshChanged) &&
        swapchain.IsVSyncEnabled() &&
        m_impl->monitorSwitchCooldownFrames == 0u)
    {
        // Drop pacing history when output timing domain changes.
        m_impl->ResetPresentPacingHistory();
        m_impl->monitorSwitchCooldownFrames = 30u;
        (void)swapchain.Recreate(m_width, m_height);
        return false;
    }

    double waitFenceMs      = 0.0;
    double acquireImageMs   = 0.0;
    double resetPoolMs      = 0.0;
    double beginCmdMs       = 0.0;
    double frameGraphResetMs = 0.0;

    auto pushBeginFrameTimingToTracy = [&]()
    {
        TracyPlot("Renderer/BeginFrame/WaitFenceMs", waitFenceMs);
        TracyPlot("Renderer/BeginFrame/AcquireImageMs", acquireImageMs);
        TracyPlot("Renderer/BeginFrame/ResetPoolMs", resetPoolMs);
        TracyPlot("Renderer/BeginFrame/BeginCmdMs", beginCmdMs);
        TracyPlot("Renderer/BeginFrame/FrameGraphResetMs", frameGraphResetMs);
    };

    // Wait for this frame's previous GPU work to complete.
    // On timeout/failure, skip the frame instead of hard-freezing the app.
    auto t0 = Clock::now();
    {
        ZoneScopedN("WaitForFrameFence");
        CPU_SCOPED_TIMER("WaitForFrameFence");
    static constexpr u64 kBeginFrameFenceWaitBudgetNs = 50ull * 1000ull * 1000ull; // 50 ms
    if (!sync.WaitForFence(m_currentFrame, kBeginFrameFenceWaitBudgetNs))
    {
        auto t1 = Clock::now();
        waitFenceMs = durationMs(t0, t1);
        m_impl->beginFrameFenceWaitMs = static_cast<f32>(waitFenceMs);
        pushBeginFrameTimingToTracy();
        m_impl->beginFrameCpuMs = static_cast<f32>(durationMs(beginFrameStart, Clock::now()));
        return false;
    }
    }
    auto t1 = Clock::now();
    waitFenceMs = durationMs(t0, t1);
    m_impl->beginFrameFenceWaitMs = static_cast<f32>(waitFenceMs);

    {
        ZoneScopedN("ResourceDeletionQueueFlush");
        CPU_SCOPED_TIMER("ResourceDeletionQueueFlush");
        m_impl->FlushRetireQueue(m_currentFrame);
    }

    auto& pickReadback = m_impl->selectionPickReadback[m_currentFrame];
    if (pickReadback.pending && pickReadback.buffer.mappedData != nullptr)
    {
        const u8* pixel = static_cast<const u8*>(pickReadback.buffer.mappedData);
        m_impl->selectionPickResultObjectId =
            static_cast<u32>(pixel[0]) |
            (static_cast<u32>(pixel[1]) << 8u) |
            (static_cast<u32>(pixel[2]) << 16u) |
            (static_cast<u32>(pixel[3]) << 24u);
        m_impl->selectionPickResultAvailable = true;
        pickReadback.pending = false;
    }

    // Acquire the next swapchain image
    auto t2 = Clock::now();
    VkResult result = VK_ERROR_UNKNOWN;
    {
        ZoneScopedN("AcquireSwapchainImage");
        CPU_SCOPED_TIMER("AcquireSwapchainImage");
        result = swapchain.AcquireNextImage(
            sync.ImageAvailableSemaphore(m_currentFrame),
            m_impl->imageIndex);
    }
    auto t3 = Clock::now();
    acquireImageMs = durationMs(t2, t3);
    m_impl->beginFrameAcquireMs = static_cast<f32>(acquireImageMs);

    if (result == VK_ERROR_OUT_OF_DATE_KHR)
    {
        pushBeginFrameTimingToTracy();
        m_impl->beginFrameCpuMs = static_cast<f32>(durationMs(beginFrameStart, Clock::now()));
        (void)swapchain.Recreate(m_width, m_height);
        return false; // Skip this frame
    }

    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to acquire swapchain image (VkResult=%d)", static_cast<i32>(result));
        pushBeginFrameTimingToTracy();
        m_impl->beginFrameCpuMs = static_cast<f32>(durationMs(beginFrameStart, Clock::now()));
        return false;
    }

    {
        ZoneScopedN("ResetFrameFence");
        CPU_SCOPED_TIMER("ResetFrameFence");
        sync.ResetFence(m_currentFrame);
    }

    auto t4 = Clock::now();
    commands.ResetPool(m_currentFrame);
    auto t5 = Clock::now();
    resetPoolMs = durationMs(t4, t5);

    Runtime::ProfilerManager::Get().BeginFrame(m_currentFrame);

    // Begin command buffer recording
    auto t6 = Clock::now();
    VkCommandBuffer cmd = commands.BeginFrame(m_currentFrame);
    auto t7 = Clock::now();
    beginCmdMs = durationMs(t6, t7);

    Runtime::ProfilerManager::Get().BeginGPUFrame(cmd, m_currentFrame);

    // Phase 9: Reset the frame graph for this frame.
    // All swapchain image transitions, dynamic rendering begin/end, and barriers
    // are now managed by FrameGraphBuilder::Execute(), not here.
    auto t8 = Clock::now();
    m_impl->frameGraph.Reset(m_currentFrame,
                             static_cast<void*>(cmd),
                             m_impl->imageIndex);
    auto t9 = Clock::now();
    frameGraphResetMs = durationMs(t8, t9);

    pushBeginFrameTimingToTracy();

    m_impl->sceneDrawCount = 0;
    m_impl->foliageDrawCount = 0;
    m_impl->grassDrawCount = 0;
    m_impl->submittedFoliageHismBatchKeys.clear();
    m_impl->submittedGrassBatchList.clear();
    for (auto& [_, grassBatch] : m_impl->foliageHismBatchCache)
    {
        grassBatch.gpuGenerationRecordedThisFrame = false;
        grassBatch.gpuGeneratedCount = 0u;
        grassBatch.gpuDroppedCount = 0u;
    }
    m_impl->grassBatchDrawRecordCount = 0;
    m_impl->grassBatchesPrepared = false;
    m_impl->sceneIndirectCommandCount = 0;
    m_impl->sceneGpuBoneMatrixCount = 0;
    m_impl->selectedSceneDrawCount = 0;
    m_impl->editorBoundsDrawCount = 0;
    m_impl->frameInstancedBatchCount = 0;
    m_impl->frameSceneDrawCommandCount = 0;
    m_impl->frameSceneLogicalDrawCount = 0;
    m_impl->sceneDrawQueueOverflowWarned = false;
    m_impl->foliageDrawQueueOverflowWarned = false;
    m_impl->grassDrawQueueOverflowWarned = false;
    m_impl->lastFrameBindlessMeshStats = {};
    m_impl->lastFrameDiagnostics.commandBuffersSubmitted = 0u;
    m_impl->lastFrameDiagnostics.renderQueuesSubmitted = 0u;
    m_impl->lastFrameDiagnostics.drawCallsSubmitted = 0u;
    m_impl->lastFrameDiagnostics.descriptorSetsAllocated = 0u;
    m_impl->lastFrameDiagnostics.descriptorSetsUpdated = 0u;
    m_impl->lastFrameDiagnostics.buffersCreated = 0u;
    m_impl->lastFrameDiagnostics.texturesCreated = 0u;
    m_impl->lastFrameDiagnostics.stagingUploads = 0u;
    m_impl->lastFrameDiagnostics.gpuFrameTimeMs = 0.0f;
    m_impl->beginFrameCpuMs = static_cast<f32>(durationMs(beginFrameStart, Clock::now()));
    m_impl->frameRenderingActive = true;
    ++m_impl->beginFrameAccepted;

    return true;
}

void Renderer::EndFrame()
{
    GEN_ASSERT(m_isInitialized, "Renderer not initialized");
    ZoneScopedN("Renderer::EndFrame");
    const auto endFrameStart = std::chrono::high_resolution_clock::now();

    using Clock = std::chrono::high_resolution_clock;

    auto durationMs = [](const Clock::time_point& start, const Clock::time_point& end) -> double
    {
        return std::chrono::duration<double, std::milli>(end - start).count();
    };

    auto& sync      = m_impl->sync;
    auto& swapchain = m_impl->swapchain;
    auto& commands  = m_impl->commands;
    auto& device    = m_impl->device;

    double frameGraphCompileMs = 0.0;
    double frameGraphExecuteMs = 0.0;
    double endCmdMs            = 0.0;
    double queueSubmitMs       = 0.0;
    double presentMs           = 0.0;

    auto pushEndFrameTimingToTracy = [&]()
    {
        TracyPlot("Renderer/EndFrame/FrameGraphCompileMs", frameGraphCompileMs);
        TracyPlot("Renderer/EndFrame/FrameGraphExecuteMs", frameGraphExecuteMs);
        TracyPlot("Renderer/EndFrame/EndCmdMs", endCmdMs);
        TracyPlot("Renderer/EndFrame/QueueSubmitMs", queueSubmitMs);
        TracyPlot("Renderer/EndFrame/PresentMs", presentMs);
    };

    // Phase 9: Compile and execute the frame graph.
    // This inserts all barriers, begins/ends dynamic rendering per pass,
    // and transitions the backbuffer to PRESENT_SRC_KHR at the end.
    auto t0 = Clock::now();
    {
        ZoneScopedN("FlushRenderQueues");
        CPU_SCOPED_TIMER("FlushRenderQueues");
        m_impl->frameGraph.Compile();
    }
    auto t1 = Clock::now();
    frameGraphCompileMs = durationMs(t0, t1);

    auto t2 = Clock::now();
    {
        ZoneScopedN("BuildCommandBuffers");
        CPU_SCOPED_TIMER("BuildCommandBuffers");
        m_impl->frameGraph.Execute();
    }
    auto t3 = Clock::now();
    frameGraphExecuteMs = durationMs(t2, t3);

    {
        ZoneScopedN("BufferUploadFlush");
        CPU_SCOPED_TIMER("BufferUploadFlush");
    }
    {
        ZoneScopedN("TextureUploadFlush");
        CPU_SCOPED_TIMER("TextureUploadFlush");
    }
    {
        ZoneScopedN("DescriptorGarbageCollection");
        CPU_SCOPED_TIMER("DescriptorGarbageCollection");
    }

    TracyVkCollect(m_impl->tracyVkCtx, commands.PrimaryCommandBuffer(m_currentFrame));

    // End command buffer
    auto t4 = Clock::now();
    commands.EndFrame(m_currentFrame);
    auto t5 = Clock::now();
    endCmdMs = durationMs(t4, t5);

    // Submit command buffer
    VkCommandBuffer cmd            = commands.PrimaryCommandBuffer(m_currentFrame);
    VkSemaphore waitSemaphores[]   = { sync.ImageAvailableSemaphore(m_currentFrame) };
    VkSemaphore signalSemaphores[] = { sync.RenderFinishedSemaphoreForImage(m_impl->imageIndex) };
    VkPipelineStageFlags waitStages[] = { VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT };

    VkSubmitInfo submitInfo{};
    submitInfo.sType                = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.waitSemaphoreCount   = 1;
    submitInfo.pWaitSemaphores      = waitSemaphores;
    submitInfo.pWaitDstStageMask    = waitStages;
    submitInfo.commandBufferCount   = 1;
    submitInfo.pCommandBuffers      = &cmd;
    submitInfo.signalSemaphoreCount = 1;
    submitInfo.pSignalSemaphores    = signalSemaphores;

    auto t6 = Clock::now();
    VkResult result = VK_ERROR_UNKNOWN;
    {
        ZoneScopedN("SubmitCommandBuffers");
        CPU_SCOPED_TIMER("SubmitCommandBuffers");
        result = vkQueueSubmit(
            device.GraphicsQueue(), 1, &submitInfo,
            sync.InFlightFence(m_currentFrame));
    }
    auto t7 = Clock::now();
    queueSubmitMs = durationMs(t6, t7);

    if (result != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to submit draw command buffer (VkResult=%d)", static_cast<i32>(result));
    }

    // Present
    auto t8 = Clock::now();
    VkResult presentResult = VK_ERROR_UNKNOWN;
    {
        ZoneScopedN("PresentSwapchainImage");
        CPU_SCOPED_TIMER("PresentSwapchainImage");
        presentResult = swapchain.Present(
            sync.RenderFinishedSemaphoreForImage(m_impl->imageIndex),
            m_impl->imageIndex);
    }
    auto t9 = Clock::now();
    presentMs = durationMs(t8, t9);

    pushEndFrameTimingToTracy();

    if (presentResult == VK_ERROR_OUT_OF_DATE_KHR ||
        presentResult == VK_SUBOPTIMAL_KHR ||
        m_framebufferResized)
    {
        m_framebufferResized = false;
        (void)swapchain.Recreate(m_width, m_height);
    }

    {
        ZoneScopedN("GPUProfilerResolve");
        CPU_SCOPED_TIMER("GPUProfilerResolve");
        Runtime::ProfilerManager::Get().EndFrame();
    }

    m_impl->lastFrameDrawCallCount = m_impl->frameSceneDrawCommandCount;
    m_impl->lastFrameBatchCount = m_impl->frameInstancedBatchCount;
    m_impl->lastFrameLogicalDrawCount = m_impl->frameSceneLogicalDrawCount;
    m_impl->lastFrameSceneItemCount = m_impl->sceneDrawCount;
    m_impl->lastFrameStaticBatchCount = m_impl->frameInstancedBatchCount;
    m_impl->lastFrameDynamicBatchCount = 0;

    if (presentResult == VK_SUCCESS || presentResult == VK_SUBOPTIMAL_KHR)
    {
        const auto now = std::chrono::steady_clock::now();
        if (m_impl->hasLastPresentTime)
        {
            const f32 dtMs = static_cast<f32>(std::chrono::duration<double, std::milli>(
                now - m_impl->lastPresentTime).count());
            if (dtMs > 0.0f)
            {
                const f32 instFps = 1000.0f / dtMs;
                if (m_impl->presentedFpsEwma <= 0.0f)
                {
                    m_impl->presentedFpsEwma = instFps;
                }
                else
                {
                    m_impl->presentedFpsEwma = m_impl->presentedFpsEwma * 0.90f + instFps * 0.10f;
                }

                m_impl->presentIntervalsMs[m_impl->presentIntervalCursor] = dtMs;
                m_impl->presentIntervalCursor =
                    (m_impl->presentIntervalCursor + 1u) % Impl::kPresentIntervalHistory;
                if (m_impl->presentIntervalCount < Impl::kPresentIntervalHistory)
                {
                    ++m_impl->presentIntervalCount;
                }
            }
        }

        m_impl->lastPresentTime = now;
        m_impl->hasLastPresentTime = true;
        ++m_impl->presentedFrames;

        // Explicit monitor-refresh pacing is only for mailbox-driven VSync.
        // FIFO present modes are already refresh-paced by the presentation engine.
        if (swapchain.IsVSyncEnabled() &&
            PresentModeNeedsCpuRefreshPacing(swapchain.Info().presentMode) &&
            m_impl->activeMonitorRefreshHz > 1.0f)
        {
            using Clock = std::chrono::steady_clock;
            const f64 frameIntervalMs = 1000.0 / static_cast<f64>(m_impl->activeMonitorRefreshHz);
            const auto frameInterval = std::chrono::duration_cast<Clock::duration>(
                std::chrono::duration<f64, std::milli>(frameIntervalMs));

            if (!m_impl->hasNextPacedFrameTime)
            {
                m_impl->nextPacedFrameTime = now + frameInterval;
                m_impl->hasNextPacedFrameTime = true;
            }
            else
            {
                m_impl->nextPacedFrameTime += frameInterval;
            }

            const auto paceNow = Clock::now();
            if (m_impl->nextPacedFrameTime <= paceNow)
            {
                // The frame was already slower than the monitor interval. Do not add
                // another full refresh delay; resume from the current frame boundary.
                m_impl->nextPacedFrameTime = paceNow;
            }
            else
            {
                auto remaining = m_impl->nextPacedFrameTime - paceNow;
                if (remaining > std::chrono::milliseconds(2))
                {
                    std::this_thread::sleep_for(remaining - std::chrono::milliseconds(1));
                }
                while (Clock::now() < m_impl->nextPacedFrameTime)
                {
                    std::this_thread::yield();
                }
            }
        }
        else
        {
            m_impl->hasNextPacedFrameTime = false;
        }
    }

    m_impl->lastFrameDiagnostics.commandBuffersSubmitted = 1u;
    m_impl->lastFrameDiagnostics.renderQueuesSubmitted = 1u;
    m_impl->lastFrameDiagnostics.drawCallsSubmitted = m_impl->frameSceneDrawCommandCount;
    m_impl->lastFrameDiagnostics.framesInFlight = kMaxFramesInFlight;
    m_impl->lastFrameDiagnostics.frameFenceWaitTimeMs = m_impl->beginFrameFenceWaitMs;
    m_impl->lastFrameDiagnostics.acquireImageTimeMs = m_impl->beginFrameAcquireMs;
    m_impl->lastFrameDiagnostics.presentTimeMs = static_cast<f32>(presentMs);
    m_impl->lastFrameDiagnostics.gpuFrameTimeMs = 0.0f;
    m_impl->lastFrameDiagnostics.cpuFrameTimeMs =
        m_impl->beginFrameCpuMs + static_cast<f32>(durationMs(endFrameStart, Clock::now()));

    TracyPlot("Renderer/FrameDiagnostics/FrameFenceWaitMs", m_impl->lastFrameDiagnostics.frameFenceWaitTimeMs);
    TracyPlot("Renderer/FrameDiagnostics/AcquireImageMs", m_impl->lastFrameDiagnostics.acquireImageTimeMs);
    TracyPlot("Renderer/FrameDiagnostics/PresentMs", m_impl->lastFrameDiagnostics.presentTimeMs);
    TracyPlot("Renderer/FrameDiagnostics/CpuFrameMs", m_impl->lastFrameDiagnostics.cpuFrameTimeMs);
    TracyPlot("Renderer/FrameDiagnostics/DeletionQueueSize", static_cast<double>(m_impl->lastFrameDiagnostics.deletionQueueSize));

    m_impl->frameRenderingActive = false;

    // Advance to next frame
    m_currentFrame = (m_currentFrame + 1) % kMaxFramesInFlight;
}

void Renderer::OnResize(u32 width, u32 height)
{
    m_width  = width;
    m_height = height;
    m_framebufferResized = true;
}

RendererFrameStats Renderer::GetFrameStats() const
{
    RendererFrameStats stats{};
    if (m_impl == nullptr)
    {
        return stats;
    }

    stats.presentedFps = m_impl->presentedFpsEwma;
    stats.beginFrameAttempts = m_impl->beginFrameAttempts;
    stats.beginFrameAccepted = m_impl->beginFrameAccepted;
    stats.presentedFrames = m_impl->presentedFrames;
    stats.vsyncEnabled = m_impl->swapchain.IsVSyncEnabled();
    stats.presentMode = ToRendererPresentMode(m_impl->swapchain.Info().presentMode);
    stats.activeOutputRefreshHz = m_impl->activeMonitorRefreshHz;
    stats.activeOutputId = static_cast<u64>(m_impl->activeNativeMonitorId);

    if (m_impl->beginFrameAttempts > 0)
    {
        const double skipped =
            static_cast<double>(m_impl->beginFrameAttempts - m_impl->beginFrameAccepted);
        stats.skippedBeginFramePercent =
            static_cast<f32>((skipped * 100.0) / static_cast<double>(m_impl->beginFrameAttempts));
    }

    const auto now = std::chrono::steady_clock::now();
    const double elapsedSeconds = std::chrono::duration<double>(now - m_impl->statsStartTime).count();
    if (elapsedSeconds > 0.0)
    {
        stats.averagePresentedFps = static_cast<f32>(
            static_cast<double>(m_impl->presentedFrames) / elapsedSeconds);
    }

    const u32 n = m_impl->presentIntervalCount;
    if (n > 0)
    {
        f32 sorted[Impl::kPresentIntervalHistory]{};
        f32 sum = 0.0f;
        for (u32 i = 0; i < n; ++i)
        {
            sorted[i] = m_impl->presentIntervalsMs[i];
            sum += sorted[i];
        }

        stats.presentIntervalAvgMs = sum / static_cast<f32>(n);

        std::sort(sorted, sorted + n);
        const u32 p95Index = static_cast<u32>(std::floor((static_cast<f32>(n - 1u)) * 0.95f));
        const u32 p99Index = static_cast<u32>(std::floor((static_cast<f32>(n - 1u)) * 0.99f));
        stats.presentIntervalP95Ms = sorted[p95Index];
        stats.presentIntervalP99Ms = sorted[p99Index];

        f32 variance = 0.0f;
        for (u32 i = 0; i < n; ++i)
        {
            const f32 d = m_impl->presentIntervalsMs[i] - stats.presentIntervalAvgMs;
            variance += d * d;
        }
        stats.presentJitterMs = std::sqrt(variance / static_cast<f32>(n));
    }

    return stats;
}

void Renderer::SetVSyncEnabled(bool enabled)
{
    GEN_ASSERT(m_isInitialized, "Renderer not initialized");
    if (m_impl->swapchain.IsVSyncEnabled() == enabled)
    {
        return;
    }

    m_impl->swapchain.SetVSyncEnabled(enabled);
    m_impl->ResetPresentPacingHistory();
    (void)m_impl->swapchain.Recreate(m_width, m_height);
}

bool Renderer::IsVSyncEnabled() const
{
    return (m_impl != nullptr) ? m_impl->swapchain.IsVSyncEnabled() : true;
}

u32 Renderer::GetLastFrameDrawCallCount() const
{
    return (m_impl != nullptr) ? m_impl->lastFrameDrawCallCount : 0u;
}

u32 Renderer::GetLastFrameBatchCount() const
{
    return (m_impl != nullptr) ? m_impl->lastFrameBatchCount : 0u;
}

u32 Renderer::GetLastFrameLogicalDrawCount() const
{
    return (m_impl != nullptr) ? m_impl->lastFrameLogicalDrawCount : 0u;
}

u32 Renderer::GetLastFrameSceneItemCount() const
{
    return (m_impl != nullptr) ? m_impl->lastFrameSceneItemCount : 0u;
}

u32 Renderer::GetLastFrameStaticBatchCount() const
{
    return (m_impl != nullptr) ? m_impl->lastFrameStaticBatchCount : 0u;
}

u32 Renderer::GetLastFrameDynamicBatchCount() const
{
    return (m_impl != nullptr) ? m_impl->lastFrameDynamicBatchCount : 0u;
}

BindlessMeshStats Renderer::GetLastFrameBindlessMeshStats() const
{
    return (m_impl != nullptr) ? m_impl->lastFrameBindlessMeshStats : BindlessMeshStats{};
}

ProceduralGrassGpuDebugStats Renderer::GetLastFrameProceduralGrassGpuDebugStats() const
{
    return (m_impl != nullptr) ? m_impl->lastFrameProceduralGrassGpuDebugStats : ProceduralGrassGpuDebugStats{};
}

RendererFrameDiagnostics Renderer::GetLastFrameDiagnostics() const
{
    return (m_impl != nullptr) ? m_impl->lastFrameDiagnostics : RendererFrameDiagnostics{};
}

void Renderer::SetPointLights(Span<const PointLightData> lights)
{
    GEN_ASSERT(m_isInitialized, "Renderer not initialized");
    const u32 count = std::min(static_cast<u32>(lights.Size()), kMaxPointLights);
    m_impl->pointLightCount = count;
    for (u32 i = 0; i < count; ++i)
    {
        m_impl->pointLights[i] = lights[i];
    }
}

void Renderer::SetSpotLights(Span<const SpotLightData> lights)
{
    GEN_ASSERT(m_isInitialized, "Renderer not initialized");
    const u32 count = std::min(static_cast<u32>(lights.Size()), kMaxSpotLights);
    m_impl->spotLightCount = count;
    for (u32 i = 0; i < count; ++i)
    {
        m_impl->spotLights[i] = lights[i];
    }
}

void Renderer::SetSkylight(const SkylightData& skylight)
{
    GEN_ASSERT(m_isInitialized, "Renderer not initialized");
    m_impl->skylight = skylight;
}

void Renderer::SetSkybox(const SkyboxData& skybox)
{
    GEN_ASSERT(m_isInitialized, "Renderer not initialized");
    m_impl->skybox = skybox;
}

void Renderer::SetSSAO(bool enabled, f32 radius, f32 bias, f32 intensity)
{
    GEN_ASSERT(m_isInitialized, "Renderer not initialized");
    m_impl->ssaoEnabled = enabled;
    m_impl->ssaoRadius = std::max(radius, 0.0f);
    m_impl->ssaoBias = std::max(bias, 0.0f);
    m_impl->ssaoIntensity = std::max(intensity, 0.0f);
}

void Renderer::SetPostProcessSettings(const PostProcessStageSettings& settings)
{
    GEN_ASSERT(m_isInitialized, "Renderer not initialized");
    m_impl->postProcessSettings = settings;

    const VkSampleCountFlagBits requestedSamples = RequestedMsaaSamples(settings.antiAliasingMode);
    VkSampleCountFlagBits deferredRequestedSamples = RequestedDeferredGBufferSamples(settings.antiAliasingMode);
    const VkPhysicalDeviceLimits& limits = m_impl->device.DeviceProperties().limits;
    const VkSampleCountFlags supportedSamples =
        limits.framebufferColorSampleCounts & limits.framebufferDepthSampleCounts;

    if (IsMsaaMode(settings.antiAliasingMode) && !m_impl->deferredMsaaResolveReady)
    {
        deferredRequestedSamples = VK_SAMPLE_COUNT_1_BIT;
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "Deferred renderer: custom MSAA resolve stage is unavailable; using 1x G-buffer attachments instead of %u samples",
            static_cast<u32>(requestedSamples));
    }

    const VkSampleCountFlagBits resolvedSamples = ClampSampleCountToSupported(deferredRequestedSamples, supportedSamples);

    if (resolvedSamples == m_impl->gbufferSampleCount)
    {
        return;
    }

    if (requestedSamples != resolvedSamples && IsMsaaMode(settings.antiAliasingMode))
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "MSAA sample fallback: requested %u, using %u",
            static_cast<u32>(requestedSamples),
            static_cast<u32>(resolvedSamples));
    }

    if (!m_impl->bindlessReady || m_impl->gbufferFrag.module == VK_NULL_HANDLE)
    {
        m_impl->gbufferSampleCount = resolvedSamples;
        return;
    }

    GraphicsPipelineDesc gbufferPipeDesc{};
    gbufferPipeDesc.vertexShader = &m_impl->bindlessVert;
    gbufferPipeDesc.fragmentShader = &m_impl->gbufferFrag;
    gbufferPipeDesc.topology = PrimitiveTopology::TriangleList;
    gbufferPipeDesc.raster.cullMode = CullMode::None;
    gbufferPipeDesc.raster.frontFace = FrontFace::CounterClockwise;
    gbufferPipeDesc.depthStencil.depthTestEnable = true;
    gbufferPipeDesc.depthStencil.depthWriteEnable = true;
    gbufferPipeDesc.depthStencil.depthCompareOp = CompareOp::GreaterOrEqual;
    gbufferPipeDesc.blend.blendEnable = false;
    gbufferPipeDesc.colorAttachmentCount = 6;
    gbufferPipeDesc.colorFormats[0] = VK_FORMAT_R8G8B8A8_UNORM;
    gbufferPipeDesc.colorFormats[1] = VK_FORMAT_R8G8B8A8_UNORM;
    gbufferPipeDesc.colorFormats[2] = VK_FORMAT_R8_UNORM;
    gbufferPipeDesc.colorFormats[3] = VK_FORMAT_R8_UNORM;
    gbufferPipeDesc.colorFormats[4] = VK_FORMAT_R8G8B8A8_UNORM;
    gbufferPipeDesc.colorFormats[5] = VK_FORMAT_R8G8_UNORM;
    gbufferPipeDesc.depthFormat = VK_FORMAT_D32_SFLOAT;
    gbufferPipeDesc.vertexBindingStride = kBindlessVertexStride;
    gbufferPipeDesc.overridePipelineLayout = m_impl->bindless.PipelineLayout();
    gbufferPipeDesc.sampleCount = resolvedSamples;

    CachedPipeline newGbufferPipeline = m_impl->pipeline.CreateGraphicsPipeline(gbufferPipeDesc);
    if (newGbufferPipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create GBuffer pipeline for MSAA sample count %u",
            static_cast<u32>(resolvedSamples));
        return;
    }

    GraphicsPipelineDesc gbufferSkinnedDesc = gbufferPipeDesc;
    gbufferSkinnedDesc.vertexShader = &m_impl->bindlessSkinnedVert;
    gbufferSkinnedDesc.vertexBindingStride = kSkinnedVertexStride;
    CachedPipeline newGbufferSkinnedPipeline = m_impl->pipeline.CreateGraphicsPipeline(gbufferSkinnedDesc);
    if (newGbufferSkinnedPipeline.pipeline == VK_NULL_HANDLE)
    {
        m_impl->pipeline.DestroyPipeline(newGbufferPipeline);
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create skinned GBuffer pipeline for MSAA sample count %u",
            static_cast<u32>(resolvedSamples));
        return;
    }

    m_impl->device.WaitIdle();
    m_impl->pipeline.DestroyPipeline(m_impl->gbufferPipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->gbufferSkinnedPipeline);
    m_impl->gbufferPipeline = newGbufferPipeline;
    m_impl->gbufferSkinnedPipeline = newGbufferSkinnedPipeline;

    for (u32 i = 0; i < m_impl->gbufferStridePipelineCount; ++i)
    {
        if (m_impl->gbufferStridePipelines[i].valid)
        {
            m_impl->pipeline.DestroyPipeline(m_impl->gbufferStridePipelines[i].pipeline);
            m_impl->gbufferStridePipelines[i] = {};
        }
    }
    m_impl->gbufferStridePipelineCount = 0;

    for (u32 i = 0; i < m_impl->grassGbufferStridePipelineCount; ++i)
    {
        if (m_impl->grassGbufferStridePipelines[i].valid)
        {
            m_impl->pipeline.DestroyPipeline(m_impl->grassGbufferStridePipelines[i].pipeline);
            m_impl->grassGbufferStridePipelines[i] = {};
        }
    }
    m_impl->grassGbufferStridePipelineCount = 0;
    m_impl->gbufferSampleCount = resolvedSamples;
    if (m_impl->offscreenEnabled && m_impl->viewportWidth > 0 && m_impl->viewportHeight > 0)
    {
        const u32 width = m_impl->viewportWidth;
        const u32 height = m_impl->viewportHeight;
        static_cast<void>(InitializeOffscreenViewport(width, height));
    }
}

void Renderer::SetWindSettings(const WindSettings& settings)
{
    GEN_ASSERT(m_isInitialized, "Renderer not initialized");

    m_impl->windSettings = settings;
    m_impl->windSettings.speed = std::max(settings.speed, 0.0f);
    m_impl->windSettings.strength = std::max(settings.strength, 0.0f);

    const f32 dirLenSq =
        settings.direction.x * settings.direction.x +
        settings.direction.y * settings.direction.y;
    if (dirLenSq > 1.0e-6f)
    {
        const f32 invLen = 1.0f / std::sqrt(dirLenSq);
        m_impl->windSettings.direction = Vec2(settings.direction.x * invLen, settings.direction.y * invLen);
    }
    else
    {
        m_impl->windSettings.direction = Vec2(1.0f, 0.0f);
    }
}

// ── GPU Resource API (Phase 7+ stubs) ───────────────────────────────────────

GPUBufferHandle Renderer::CreateBuffer(usize /*size*/, BufferUsage /*usage*/, MemoryLocation /*location*/)
{
    // TODO(renderer): Implement buffer handle pool
    return {};
}

void Renderer::DestroyBuffer(GPUBufferHandle /*handle*/)
{
    // TODO(renderer): Implement buffer destruction
}

// ── Triangle Setup / Teardown / Draw (Phase 7) ─────────────────────────────

/// @brief Hardcoded triangle vertex data — interleaved position (vec3) + color (vec3).
struct TriangleVertex
{
    f32 position[3];
    f32 color[3];
};

struct EditorBoundsVertex
{
    f32 position[3];
};

struct EditorBoundsPushConstants
{
    f32 mvp[16];
    f32 color[4];
};

static constexpr TriangleVertex kTriangleVertices[] =
{
    //  position               color
    {{ 0.0f, -0.5f, 0.0f}, {1.0f, 0.0f, 0.0f}},  // Top    — Red
    {{ 0.5f,  0.5f, 0.0f}, {0.0f, 1.0f, 0.0f}},  // Right  — Green
    {{-0.5f,  0.5f, 0.0f}, {0.0f, 0.0f, 1.0f}},  // Left   — Blue
};

bool Renderer::SetupTriangle()
{
    GEN_ASSERT(m_impl != nullptr, "Renderer not initialized");

    auto& shader   = m_impl->shader;
    auto& pipeline = m_impl->pipeline;
    auto& memory   = m_impl->memory;
    auto& device   = m_impl->device;

    // Load shaders
    m_impl->triangleVert = shader.LoadShader("Shaders/Triangle.vert.spv", VK_SHADER_STAGE_VERTEX_BIT);
    if (m_impl->triangleVert.module == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to load triangle vertex shader");
        return false;
    }

    m_impl->triangleFrag = shader.LoadShader("Shaders/Triangle.frag.spv", VK_SHADER_STAGE_FRAGMENT_BIT);
    if (m_impl->triangleFrag.module == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to load triangle fragment shader");
        return false;
    }

    // Create graphics pipeline
    GraphicsPipelineDesc pipeDesc{};
    pipeDesc.vertexShader   = &m_impl->triangleVert;
    pipeDesc.fragmentShader = &m_impl->triangleFrag;
    pipeDesc.topology       = PrimitiveTopology::TriangleList;
    pipeDesc.raster.cullMode  = CullMode::None;             // No culling for the demo triangle
    pipeDesc.raster.frontFace = FrontFace::CounterClockwise;
    pipeDesc.depthStencil.depthTestEnable  = false;
    pipeDesc.depthStencil.depthWriteEnable = false;
    pipeDesc.blend.blendEnable = false;
    pipeDesc.colorFormat = m_impl->swapchain.ImageFormat();

    m_impl->trianglePipeline = pipeline.CreateGraphicsPipeline(pipeDesc);
    if (m_impl->trianglePipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create triangle pipeline");
        return false;
    }

    // Create vertex buffer via immediate-submit pattern
    // Allocate a one-shot command buffer from the dedicated upload pool
    vkResetCommandPool(device.Device(), m_impl->uploadCommandPool, 0);

    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool        = m_impl->uploadCommandPool;
    allocInfo.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = 1;

    VkCommandBuffer uploadCmd = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(device.Device(), &allocInfo, &uploadCmd) != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to allocate triangle upload command buffer");
        return false;
    }

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(uploadCmd, &beginInfo) != VK_SUCCESS)
    {
        vkFreeCommandBuffers(device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to begin triangle upload command buffer");
        return false;
    }

    constexpr usize vertexDataSize = sizeof(kTriangleVertices);

    m_impl->triangleVertexBuffer = memory.CreateBufferWithData(
        kTriangleVertices,
        vertexDataSize,
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
        uploadCmd);

    if (vkEndCommandBuffer(uploadCmd) != VK_SUCCESS)
    {
        vkFreeCommandBuffers(device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
        if (m_impl->triangleVertexBuffer.buffer != VK_NULL_HANDLE)
        {
            m_impl->memory.DestroyBuffer(m_impl->triangleVertexBuffer);
            m_impl->triangleVertexBuffer = {};
        }
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to end triangle upload command buffer");
        return false;
    }

    // Submit and wait for completion
    VkSubmitInfo submitInfo{};
    submitInfo.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers    = &uploadCmd;

    if (vkQueueSubmit(device.GraphicsQueue(), 1, &submitInfo, VK_NULL_HANDLE) != VK_SUCCESS)
    {
        vkFreeCommandBuffers(device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
        if (m_impl->triangleVertexBuffer.buffer != VK_NULL_HANDLE)
        {
            m_impl->memory.DestroyBuffer(m_impl->triangleVertexBuffer);
            m_impl->triangleVertexBuffer = {};
        }
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to submit triangle upload command buffer");
        return false;
    }
    m_impl->WarnQueueWaitIdleDuringFrame("SetupTriangle");
    vkQueueWaitIdle(device.GraphicsQueue());
    memory.FlushDeferredBufferDestroys();

    // Free the temporary command buffer
    vkFreeCommandBuffers(device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);

    if (m_impl->triangleVertexBuffer.buffer == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create triangle vertex buffer");
        return false;
    }

    m_impl->triangleReady = true;
    GEN_LOG_INFO(Core::Log::Category::Renderer, "Triangle setup complete (Phase 7)");
    return true;
}

void Renderer::TeardownTriangle()
{
    if (m_impl == nullptr) { return; }

    m_impl->triangleReady = false;

    if (m_impl->triangleVertexBuffer.buffer != VK_NULL_HANDLE)
    {
        m_impl->memory.DestroyBuffer(m_impl->triangleVertexBuffer);
    }

    m_impl->pipeline.DestroyPipeline(m_impl->trianglePipeline);
    m_impl->shader.DestroyShader(m_impl->triangleVert);
    m_impl->shader.DestroyShader(m_impl->triangleFrag);
}

void Renderer::DrawTriangle()
{
    GEN_ASSERT(m_isInitialized, "Renderer not initialized");

    if (!m_impl->triangleReady) { return; }

    // Phase 9: Register a frame graph pass that draws the hardcoded triangle.
    // The frame graph calls the execute lambda after inserting barriers and
    // beginning dynamic rendering for the backbuffer.
    m_impl->frameGraph.AddPass("TrianglePass",
        [this](PassResources& res) -> FrameGraphBuilder::ExecuteFn
        {
            res.WriteColor(0, res.GetBackbuffer());
            return [this](CommandList& cmd)
            {
                VkCommandBuffer vkCmd = static_cast<VkCommandBuffer>(
                    cmd.GetNativeCommandBuffer());

                VulkanPipeline::BindPipeline(vkCmd, m_impl->trianglePipeline);

                VkBuffer     buffers[] = { m_impl->triangleVertexBuffer.buffer };
                VkDeviceSize offsets[] = { 0 };
                vkCmdBindVertexBuffers(vkCmd, 0, 1, buffers, offsets);

                vkCmdDraw(vkCmd, 3, 1, 0, 0);
            };
        });
}

// ── Bindless Demo Setup / Teardown / Draw (Phase 8) ────────────────────────

/// @brief Textured quad vertex — position (vec3) + UV (vec2).
struct QuadVertex
{
    f32 position[3];
    f32 normal[3];
    f32 uv[2];
    f32 tangent[4];
};

/// @brief A centered 1×1 unit quad (two triangles, CCW winding).
static constexpr QuadVertex kQuadVertices[] =
{
    //  position              normal              uv             tangent
    {{-0.5f, -0.5f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}}, // bottom-left
    {{ 0.5f, -0.5f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}}, // bottom-right
    {{ 0.5f,  0.5f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}, {1.0f, 0.0f, 0.0f, 1.0f}}, // top-right
    {{-0.5f,  0.5f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}, {1.0f, 0.0f, 0.0f, 1.0f}}, // top-left
};

static constexpr u32 kQuadIndices[] = { 0, 1, 2, 2, 3, 0 };

/// @brief A 4×4 RGBA (8-bit) checkerboard texture — neutral white/gray tiles.
static constexpr u8 kCheckerboardPixels[4 * 4 * 4] =
{
    // Row 0: white, white, gray, gray
    255,255,255,255,  255,255,255,255,  168,168,168,255,  168,168,168,255,
    // Row 1: white, white, gray, gray
    255,255,255,255,  255,255,255,255,  168,168,168,255,  168,168,168,255,
    // Row 2: gray, gray, white, white
    168,168,168,255,  168,168,168,255,  255,255,255,255,  255,255,255,255,
    // Row 3: gray, gray, white, white
    168,168,168,255,  168,168,168,255,  255,255,255,255,  255,255,255,255,
};

bool Renderer::SetupBindlessDemo()
{
    GEN_ASSERT(m_impl != nullptr, "Renderer not initialized");

    auto& shader   = m_impl->shader;
    auto& pipeline = m_impl->pipeline;
    auto& memory   = m_impl->memory;
    auto& device   = m_impl->device;
    auto& bindless = m_impl->bindless;

    // ── Load bindless shaders ────────────────────────────────────────────────

    m_impl->bindlessVert = shader.LoadShader("Shaders/Bindless.vert.spv", VK_SHADER_STAGE_VERTEX_BIT);
    if (m_impl->bindlessVert.module == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to load Bindless vertex shader");
        return false;
    }

    m_impl->bindlessSkinnedVert = shader.LoadShader("Shaders/BindlessSkinned.vert.spv", VK_SHADER_STAGE_VERTEX_BIT);
    if (m_impl->bindlessSkinnedVert.module == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to load skinned Bindless vertex shader");
        return false;
    }

    // Grass instance-buffer vertex shaders (load as non-fatal — grass falls back gracefully if absent).
    m_impl->grassBindlessVert = shader.LoadShader("Shaders/BindlessGrass.vert.spv", VK_SHADER_STAGE_VERTEX_BIT);
    m_impl->grassShadowVert   = shader.LoadShader("Shaders/BindlessGrassShadow.vert.spv", VK_SHADER_STAGE_VERTEX_BIT);
    m_impl->proceduralGrassGenerateComp = shader.LoadShader("Shaders/ProceduralGrassGenerate.comp.spv", VK_SHADER_STAGE_COMPUTE_BIT);

    m_impl->bindlessFrag = shader.LoadShader("Shaders/LightingPass.frag.spv", VK_SHADER_STAGE_FRAGMENT_BIT);
    if (m_impl->bindlessFrag.module == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to load LightingPass fragment shader");
        return false;
    }

    m_impl->terrainVert = shader.LoadShader("Shaders/Terrain.vert.spv", VK_SHADER_STAGE_VERTEX_BIT);
    if (m_impl->terrainVert.module == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to load Terrain vertex shader");
        return false;
    }

    m_impl->terrainFrag = shader.LoadShader("Shaders/Terrain.frag.spv", VK_SHADER_STAGE_FRAGMENT_BIT);
    if (m_impl->terrainFrag.module == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to load Terrain fragment shader");
        return false;
    }

    m_impl->gbufferFrag = shader.LoadShader("Shaders/GBuffer.frag.spv", VK_SHADER_STAGE_FRAGMENT_BIT);
    if (m_impl->gbufferFrag.module == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to load GBuffer fragment shader");
        return false;
    }

    m_impl->deferredLightingFrag = shader.LoadShader("Shaders/DeferredLighting.frag.spv", VK_SHADER_STAGE_FRAGMENT_BIT);
    if (m_impl->deferredLightingFrag.module == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to load DeferredLighting fragment shader");
        return false;
    }

    m_impl->deferredMsaaResolveFrag = shader.LoadShader("Shaders/DeferredMsaaResolve.frag.spv", VK_SHADER_STAGE_FRAGMENT_BIT);
    if (m_impl->deferredMsaaResolveFrag.module == VK_NULL_HANDLE)
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "Deferred MSAA resolve shader unavailable; deferred G-buffer MSAA will fall back to 1x until the shader artifact is present");
    }

    m_impl->transparentRefractionFrag = shader.LoadShader("Shaders/TransparentRefraction.frag.spv", VK_SHADER_STAGE_FRAGMENT_BIT);
    if (m_impl->transparentRefractionFrag.module == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to load transparent refraction fragment shader");
        return false;
    }

    // ── Create bindless pipeline ─────────────────────────────────────────────

    GraphicsPipelineDesc pipeDesc{};
    pipeDesc.vertexShader          = &m_impl->bindlessVert;
    pipeDesc.fragmentShader        = &m_impl->bindlessFrag;
    pipeDesc.topology              = PrimitiveTopology::TriangleList;
    pipeDesc.raster.cullMode       = CullMode::None;
    pipeDesc.raster.frontFace      = FrontFace::CounterClockwise;
    pipeDesc.depthStencil.depthTestEnable  = true;
    pipeDesc.depthStencil.depthWriteEnable = true;
    pipeDesc.depthStencil.depthCompareOp = CompareOp::GreaterOrEqual;
    pipeDesc.blend.blendEnable     = false;
    pipeDesc.colorFormat           = kSceneHdrFormat;
    pipeDesc.depthFormat           = VK_FORMAT_D32_SFLOAT;
    pipeDesc.vertexBindingStride   = kBindlessVertexStride;
    pipeDesc.overridePipelineLayout = bindless.PipelineLayout();  // Bindless owns the layout

    m_impl->bindlessPipeline = pipeline.CreateGraphicsPipeline(pipeDesc);
    if (m_impl->bindlessPipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create bindless pipeline");
        return false;
    }

    GraphicsPipelineDesc terrainPipeDesc = pipeDesc;
    terrainPipeDesc.vertexShader = &m_impl->terrainVert;
    terrainPipeDesc.fragmentShader = &m_impl->terrainFrag;
    m_impl->terrainPipeline = pipeline.CreateGraphicsPipeline(terrainPipeDesc);
    if (m_impl->terrainPipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create terrain pipeline");
        return false;
    }

    GraphicsPipelineDesc wirePipeDesc = pipeDesc;
    wirePipeDesc.raster.polygonMode = PolygonMode::Line;
    wirePipeDesc.raster.lineWidth = 1.0f;
    wirePipeDesc.depthStencil.depthTestEnable = false;
    wirePipeDesc.depthStencil.depthWriteEnable = false;
    wirePipeDesc.blend.blendEnable = true;
    wirePipeDesc.blend.srcColorFactor = BlendFactor::SrcAlpha;
    wirePipeDesc.blend.dstColorFactor = BlendFactor::OneMinusSrcAlpha;
    wirePipeDesc.blend.colorBlendOp = BlendOp::Add;
    wirePipeDesc.blend.srcAlphaFactor = BlendFactor::One;
    wirePipeDesc.blend.dstAlphaFactor = BlendFactor::OneMinusSrcAlpha;
    wirePipeDesc.blend.alphaBlendOp = BlendOp::Add;
    m_impl->bindlessWirePipeline = pipeline.CreateGraphicsPipeline(wirePipeDesc);
    if (m_impl->bindlessWirePipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create bindless wireframe pipeline");
        return false;
    }

    GraphicsPipelineDesc skinnedPipeDesc = pipeDesc;
    skinnedPipeDesc.vertexShader = &m_impl->bindlessSkinnedVert;
    skinnedPipeDesc.vertexBindingStride = kSkinnedVertexStride;
    m_impl->bindlessSkinnedPipeline = pipeline.CreateGraphicsPipeline(skinnedPipeDesc);
    if (m_impl->bindlessSkinnedPipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create skinned bindless pipeline");
        return false;
    }

    GraphicsPipelineDesc transparentPipeDesc = pipeDesc;
    transparentPipeDesc.depthStencil.depthWriteEnable = false;
    transparentPipeDesc.blend.blendEnable = true;
    transparentPipeDesc.blend.srcColorFactor = BlendFactor::SrcAlpha;
    transparentPipeDesc.blend.dstColorFactor = BlendFactor::OneMinusSrcAlpha;
    transparentPipeDesc.blend.colorBlendOp = BlendOp::Add;
    transparentPipeDesc.blend.srcAlphaFactor = BlendFactor::One;
    transparentPipeDesc.blend.dstAlphaFactor = BlendFactor::OneMinusSrcAlpha;
    transparentPipeDesc.blend.alphaBlendOp = BlendOp::Add;
    m_impl->bindlessTransparentPipeline = pipeline.CreateGraphicsPipeline(transparentPipeDesc);
    if (m_impl->bindlessTransparentPipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create transparent bindless pipeline");
        return false;
    }

    GraphicsPipelineDesc transparentSkinnedPipeDesc = transparentPipeDesc;
    transparentSkinnedPipeDesc.vertexShader = &m_impl->bindlessSkinnedVert;
    transparentSkinnedPipeDesc.vertexBindingStride = kSkinnedVertexStride;
    m_impl->bindlessTransparentSkinnedPipeline = pipeline.CreateGraphicsPipeline(transparentSkinnedPipeDesc);
    if (m_impl->bindlessTransparentSkinnedPipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create skinned transparent bindless pipeline");
        return false;
    }

    GraphicsPipelineDesc refractionPipeDesc = transparentPipeDesc;
    refractionPipeDesc.fragmentShader = &m_impl->transparentRefractionFrag;
    refractionPipeDesc.blend.blendEnable = true;
    m_impl->bindlessRefractionPipeline = pipeline.CreateGraphicsPipeline(refractionPipeDesc);
    if (m_impl->bindlessRefractionPipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create refraction bindless pipeline");
        return false;
    }

    GraphicsPipelineDesc refractionSkinnedPipeDesc = refractionPipeDesc;
    refractionSkinnedPipeDesc.vertexShader = &m_impl->bindlessSkinnedVert;
    refractionSkinnedPipeDesc.vertexBindingStride = kSkinnedVertexStride;
    m_impl->bindlessRefractionSkinnedPipeline = pipeline.CreateGraphicsPipeline(refractionSkinnedPipeDesc);
    if (m_impl->bindlessRefractionSkinnedPipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create skinned refraction bindless pipeline");
        return false;
    }

    GraphicsPipelineDesc gbufferPipeDesc = pipeDesc;
    gbufferPipeDesc.fragmentShader = &m_impl->gbufferFrag;
    gbufferPipeDesc.colorAttachmentCount = 6;
    gbufferPipeDesc.colorFormats[0] = VK_FORMAT_R8G8B8A8_UNORM;
    gbufferPipeDesc.colorFormats[1] = VK_FORMAT_R8G8B8A8_UNORM;
    gbufferPipeDesc.colorFormats[2] = VK_FORMAT_R8_UNORM;
    gbufferPipeDesc.colorFormats[3] = VK_FORMAT_R8_UNORM;
    gbufferPipeDesc.colorFormats[4] = VK_FORMAT_R8G8B8A8_UNORM;
    gbufferPipeDesc.colorFormats[5] = VK_FORMAT_R8G8_UNORM;
    gbufferPipeDesc.depthFormat = VK_FORMAT_D32_SFLOAT;
    gbufferPipeDesc.sampleCount = m_impl->gbufferSampleCount;
    m_impl->gbufferPipeline = pipeline.CreateGraphicsPipeline(gbufferPipeDesc);
    if (m_impl->gbufferPipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create GBuffer pipeline");
        return false;
    }

    GraphicsPipelineDesc gbufferSkinnedDesc = gbufferPipeDesc;
    gbufferSkinnedDesc.vertexShader = &m_impl->bindlessSkinnedVert;
    gbufferSkinnedDesc.vertexBindingStride = kSkinnedVertexStride;
    m_impl->gbufferSkinnedPipeline = pipeline.CreateGraphicsPipeline(gbufferSkinnedDesc);
    if (m_impl->gbufferSkinnedPipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create skinned GBuffer pipeline");
        return false;
    }

    // ── Create grass instance-buffer pipelines ───────────────────────────────
    // These use the same fragment shaders as the regular bindless pipelines but
    // pair them with the grass-specific vertex shaders that read model matrices
    // from per-instance vertex attributes (binding 1) instead of the SSBO.
    // Only created when the grass shaders are available.

    static constexpr u32 kGrassInstanceStride = 64u; // sizeof(Mat4x4)

    if (m_impl->grassBindlessVert.module != VK_NULL_HANDLE)
    {
        GraphicsPipelineDesc grassMainDesc = pipeDesc;
        grassMainDesc.vertexShader               = &m_impl->grassBindlessVert;
        grassMainDesc.vertexBindingStride         = kBindlessVertexStride;
        grassMainDesc.instanceVertexBindingStride = kGrassInstanceStride;
        grassMainDesc.instanceVertexFirstLocation = 4u;
        m_impl->grassBindlessPipeline = pipeline.CreateGraphicsPipeline(grassMainDesc);
        if (m_impl->grassBindlessPipeline.pipeline == VK_NULL_HANDLE)
        {
            GEN_LOG_WARN(Core::Log::Category::Renderer, "Failed to create grass main pipeline — grass will render on old path");
        }

        GraphicsPipelineDesc grassGbufferDesc = gbufferPipeDesc;
        grassGbufferDesc.vertexShader               = &m_impl->grassBindlessVert;
        grassGbufferDesc.vertexBindingStride         = kBindlessVertexStride;
        grassGbufferDesc.instanceVertexBindingStride = kGrassInstanceStride;
        grassGbufferDesc.instanceVertexFirstLocation = 4u;
        m_impl->grassGbufferPipeline = pipeline.CreateGraphicsPipeline(grassGbufferDesc);
        if (m_impl->grassGbufferPipeline.pipeline == VK_NULL_HANDLE)
        {
            GEN_LOG_WARN(Core::Log::Category::Renderer, "Failed to create grass GBuffer pipeline — grass will render on old path");
        }
    }

    m_impl->selectionIdFrag = shader.LoadShader("Shaders/EditorSelectionId.frag.spv", VK_SHADER_STAGE_FRAGMENT_BIT);
    m_impl->selectionMaskVert = shader.LoadShader("Shaders/EditorSelectionMask.vert.spv", VK_SHADER_STAGE_VERTEX_BIT);
    m_impl->selectionMaskFrag = shader.LoadShader("Shaders/EditorSelectionMask.frag.spv", VK_SHADER_STAGE_FRAGMENT_BIT);
    m_impl->fullscreenTriVert = shader.LoadShader("Shaders/FullscreenTri.vert.spv", VK_SHADER_STAGE_VERTEX_BIT);
    m_impl->selectionEdgeFrag = shader.LoadShader("Shaders/EditorSelectionEdge.frag.spv", VK_SHADER_STAGE_FRAGMENT_BIT);
    m_impl->selectionCompositeFrag = shader.LoadShader("Shaders/EditorSelectionComposite.frag.spv", VK_SHADER_STAGE_FRAGMENT_BIT);
    m_impl->skyboxFrag = shader.LoadShader("Shaders/Skybox.frag.spv", VK_SHADER_STAGE_FRAGMENT_BIT);
    m_impl->depthDebugFrag = shader.LoadShader("Shaders/DepthDebug.frag.spv", VK_SHADER_STAGE_FRAGMENT_BIT);
    m_impl->ssaoFrag = shader.LoadShader("Shaders/SSAO.frag.spv", VK_SHADER_STAGE_FRAGMENT_BIT);
    m_impl->ssaoBlurFrag = shader.LoadShader("Shaders/SSAOBlur.frag.spv", VK_SHADER_STAGE_FRAGMENT_BIT);
    m_impl->ssaoCompositeFrag = shader.LoadShader("Shaders/SSAOComposite.frag.spv", VK_SHADER_STAGE_FRAGMENT_BIT);
    m_impl->bloomExtractFrag = shader.LoadShader("Shaders/BloomExtract.frag.spv", VK_SHADER_STAGE_FRAGMENT_BIT);
    m_impl->bloomCompositeFrag = shader.LoadShader("Shaders/BloomComposite.frag.spv", VK_SHADER_STAGE_FRAGMENT_BIT);
    m_impl->tonemapDisplayFrag = shader.LoadShader("Shaders/TonemapDisplay.frag.spv", VK_SHADER_STAGE_FRAGMENT_BIT);
    m_impl->fxaaFrag = shader.LoadShader("Shaders/FXAA.frag.spv", VK_SHADER_STAGE_FRAGMENT_BIT);
    m_impl->taaFrag = shader.LoadShader("Shaders/TAA.frag.spv", VK_SHADER_STAGE_FRAGMENT_BIT);
    m_impl->smaaEdgeFrag = shader.LoadShader("Shaders/SMAAEdge.frag.spv", VK_SHADER_STAGE_FRAGMENT_BIT);
    m_impl->smaaBlendFrag = shader.LoadShader("Shaders/SMAABlend.frag.spv", VK_SHADER_STAGE_FRAGMENT_BIT);
    m_impl->smaaNeighborhoodFrag = shader.LoadShader("Shaders/SMAA.frag.spv", VK_SHADER_STAGE_FRAGMENT_BIT);
    m_impl->editorBoundsVert = shader.LoadShader("Shaders/EditorBounds.vert.spv", VK_SHADER_STAGE_VERTEX_BIT);
    m_impl->editorBoundsFrag = shader.LoadShader("Shaders/EditorBounds.frag.spv", VK_SHADER_STAGE_FRAGMENT_BIT);

    if (m_impl->selectionIdFrag.module == VK_NULL_HANDLE ||
        m_impl->selectionMaskVert.module == VK_NULL_HANDLE ||
        m_impl->selectionMaskFrag.module == VK_NULL_HANDLE ||
        m_impl->fullscreenTriVert.module == VK_NULL_HANDLE ||
        m_impl->transparentRefractionFrag.module == VK_NULL_HANDLE ||
        m_impl->selectionEdgeFrag.module == VK_NULL_HANDLE ||
        m_impl->selectionCompositeFrag.module == VK_NULL_HANDLE ||
        m_impl->skyboxFrag.module == VK_NULL_HANDLE ||
        m_impl->depthDebugFrag.module == VK_NULL_HANDLE ||
        m_impl->ssaoFrag.module == VK_NULL_HANDLE ||
        m_impl->ssaoBlurFrag.module == VK_NULL_HANDLE ||
        m_impl->ssaoCompositeFrag.module == VK_NULL_HANDLE ||
        m_impl->bloomExtractFrag.module == VK_NULL_HANDLE ||
        m_impl->bloomCompositeFrag.module == VK_NULL_HANDLE ||
        m_impl->tonemapDisplayFrag.module == VK_NULL_HANDLE ||
        m_impl->fxaaFrag.module == VK_NULL_HANDLE ||
        m_impl->taaFrag.module == VK_NULL_HANDLE ||
        m_impl->smaaEdgeFrag.module == VK_NULL_HANDLE ||
        m_impl->smaaBlendFrag.module == VK_NULL_HANDLE ||
        m_impl->smaaNeighborhoodFrag.module == VK_NULL_HANDLE ||
        m_impl->editorBoundsVert.module == VK_NULL_HANDLE ||
        m_impl->editorBoundsFrag.module == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to load editor selection shaders");
        return false;
    }

    if (m_impl->deferredMsaaResolveFrag.module != VK_NULL_HANDLE)
    {
        DescriptorLayoutBinding resolveBindings[3]{};
        resolveBindings[0].binding = 0;
        resolveBindings[0].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        resolveBindings[0].count = 1;
        resolveBindings[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        resolveBindings[1] = resolveBindings[0];
        resolveBindings[1].binding = 1;
        resolveBindings[2] = resolveBindings[0];
        resolveBindings[2].binding = 2;

        m_impl->deferredMsaaResolveSetLayout = CreateDescriptorSetLayout(
            device.Device(),
            resolveBindings,
            3);

        if (m_impl->deferredMsaaResolveSetLayout == VK_NULL_HANDLE)
        {
            GEN_LOG_WARN(Core::Log::Category::Renderer,
                "Failed to create deferred MSAA resolve descriptor set layout; deferred G-buffer MSAA will fall back to 1x");
        }
        else
        {
            DescriptorPoolConfig resolvePoolConfig{};
            resolvePoolConfig.maxSets = 1;
            resolvePoolConfig.maxSampledImages = 3;

            if (!m_impl->deferredMsaaResolveDescriptorPool.Initialize(&device, resolvePoolConfig))
            {
                GEN_LOG_WARN(Core::Log::Category::Renderer,
                    "Failed to create deferred MSAA resolve descriptor pool; deferred G-buffer MSAA will fall back to 1x");
                vkDestroyDescriptorSetLayout(device.Device(), m_impl->deferredMsaaResolveSetLayout, nullptr);
                m_impl->deferredMsaaResolveSetLayout = VK_NULL_HANDLE;
            }
            else
            {
                m_impl->deferredMsaaResolveSet =
                    m_impl->deferredMsaaResolveDescriptorPool.AllocateSet(m_impl->deferredMsaaResolveSetLayout);

                if (m_impl->deferredMsaaResolveSet == VK_NULL_HANDLE)
                {
                    GEN_LOG_WARN(Core::Log::Category::Renderer,
                        "Failed to allocate deferred MSAA resolve descriptor set; deferred G-buffer MSAA will fall back to 1x");
                    m_impl->deferredMsaaResolveDescriptorPool.Shutdown();
                    vkDestroyDescriptorSetLayout(device.Device(), m_impl->deferredMsaaResolveSetLayout, nullptr);
                    m_impl->deferredMsaaResolveSetLayout = VK_NULL_HANDLE;
                }
                else
                {
                    VkPipelineLayoutCreateInfo resolveLayoutInfo{};
                    resolveLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
                    resolveLayoutInfo.setLayoutCount = 1;
                    resolveLayoutInfo.pSetLayouts = &m_impl->deferredMsaaResolveSetLayout;

                    if (vkCreatePipelineLayout(device.Device(), &resolveLayoutInfo, nullptr,
                        &m_impl->deferredMsaaResolvePipelineLayout) != VK_SUCCESS)
                    {
                        GEN_LOG_WARN(Core::Log::Category::Renderer,
                            "Failed to create deferred MSAA resolve pipeline layout; deferred G-buffer MSAA will fall back to 1x");
                        m_impl->deferredMsaaResolveSet = VK_NULL_HANDLE;
                        m_impl->deferredMsaaResolveDescriptorPool.Shutdown();
                        vkDestroyDescriptorSetLayout(device.Device(), m_impl->deferredMsaaResolveSetLayout, nullptr);
                        m_impl->deferredMsaaResolveSetLayout = VK_NULL_HANDLE;
                    }
                    else
                    {
                        GraphicsPipelineDesc resolvePipeDesc{};
                        resolvePipeDesc.vertexShader = &m_impl->fullscreenTriVert;
                        resolvePipeDesc.fragmentShader = &m_impl->deferredMsaaResolveFrag;
                        resolvePipeDesc.topology = PrimitiveTopology::TriangleList;
                        resolvePipeDesc.raster.cullMode = CullMode::None;
                        resolvePipeDesc.raster.frontFace = FrontFace::CounterClockwise;
                        resolvePipeDesc.depthStencil.depthTestEnable = false;
                        resolvePipeDesc.depthStencil.depthWriteEnable = false;
                        resolvePipeDesc.blend.blendEnable = false;
                        resolvePipeDesc.colorAttachmentCount = 2;
                        resolvePipeDesc.colorFormats[0] = VK_FORMAT_R8G8B8A8_UNORM;
                        resolvePipeDesc.colorFormats[1] = VK_FORMAT_R8G8_UNORM;
                        resolvePipeDesc.depthFormat = VK_FORMAT_UNDEFINED;
                        resolvePipeDesc.vertexBindingStride = 0;
                        resolvePipeDesc.overridePipelineLayout = m_impl->deferredMsaaResolvePipelineLayout;

                        m_impl->deferredMsaaResolvePipeline = pipeline.CreateGraphicsPipeline(resolvePipeDesc);
                        if (m_impl->deferredMsaaResolvePipeline.pipeline == VK_NULL_HANDLE)
                        {
                            GEN_LOG_WARN(Core::Log::Category::Renderer,
                                "Failed to create deferred MSAA resolve pipeline; deferred G-buffer MSAA will fall back to 1x");
                            vkDestroyPipelineLayout(device.Device(), m_impl->deferredMsaaResolvePipelineLayout, nullptr);
                            m_impl->deferredMsaaResolvePipelineLayout = VK_NULL_HANDLE;
                            m_impl->deferredMsaaResolveSet = VK_NULL_HANDLE;
                            m_impl->deferredMsaaResolveDescriptorPool.Shutdown();
                            vkDestroyDescriptorSetLayout(device.Device(), m_impl->deferredMsaaResolveSetLayout, nullptr);
                            m_impl->deferredMsaaResolveSetLayout = VK_NULL_HANDLE;
                        }
                        else
                        {
                            m_impl->deferredMsaaResolveReady = true;
                        }
                    }
                }
            }
        }
    }

    GraphicsPipelineDesc selectionIdPipeDesc = pipeDesc;
    selectionIdPipeDesc.fragmentShader = &m_impl->selectionIdFrag;
    selectionIdPipeDesc.colorFormat = VK_FORMAT_R8G8B8A8_UNORM;
    selectionIdPipeDesc.depthFormat = VK_FORMAT_D32_SFLOAT;
    m_impl->selectionIdPipeline = pipeline.CreateGraphicsPipeline(selectionIdPipeDesc);
    if (m_impl->selectionIdPipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create editor selection ID pipeline");
        return false;
    }

    GraphicsPipelineDesc selectionIdSkinnedDesc = selectionIdPipeDesc;
    selectionIdSkinnedDesc.vertexShader = &m_impl->bindlessSkinnedVert;
    selectionIdSkinnedDesc.vertexBindingStride = kSkinnedVertexStride;
    m_impl->selectionIdSkinnedPipeline = pipeline.CreateGraphicsPipeline(selectionIdSkinnedDesc);
    if (m_impl->selectionIdSkinnedPipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create skinned editor selection ID pipeline");
        return false;
    }

    GraphicsPipelineDesc selectionMaskPipeDesc = pipeDesc;
    selectionMaskPipeDesc.vertexShader = &m_impl->selectionMaskVert;
    selectionMaskPipeDesc.fragmentShader = &m_impl->selectionMaskFrag;
    selectionMaskPipeDesc.colorFormat = VK_FORMAT_R8_UNORM;
    selectionMaskPipeDesc.depthFormat = VK_FORMAT_D32_SFLOAT;
    selectionMaskPipeDesc.raster.cullMode = CullMode::Back;
    selectionMaskPipeDesc.depthStencil.depthWriteEnable = false;
    selectionMaskPipeDesc.depthStencil.depthCompareOp = CompareOp::Equal;
    m_impl->selectionMaskPipeline = pipeline.CreateGraphicsPipeline(selectionMaskPipeDesc);
    if (m_impl->selectionMaskPipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create editor selection mask pipeline");
        return false;
    }

    GraphicsPipelineDesc selectionMaskSkinnedDesc = selectionMaskPipeDesc;
    selectionMaskSkinnedDesc.vertexShader = &m_impl->bindlessSkinnedVert;
    selectionMaskSkinnedDesc.vertexBindingStride = kSkinnedVertexStride;
    m_impl->selectionMaskSkinnedPipeline = pipeline.CreateGraphicsPipeline(selectionMaskSkinnedDesc);
    if (m_impl->selectionMaskSkinnedPipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create skinned editor selection mask pipeline");
        return false;
    }

    GraphicsPipelineDesc fullscreenPipeDesc{};
    fullscreenPipeDesc.vertexShader = &m_impl->fullscreenTriVert;
    fullscreenPipeDesc.fragmentShader = &m_impl->selectionEdgeFrag;
    fullscreenPipeDesc.topology = PrimitiveTopology::TriangleList;
    fullscreenPipeDesc.raster.cullMode = CullMode::None;
    fullscreenPipeDesc.raster.frontFace = FrontFace::CounterClockwise;
    fullscreenPipeDesc.depthStencil.depthTestEnable = false;
    fullscreenPipeDesc.depthStencil.depthWriteEnable = false;
    fullscreenPipeDesc.blend.blendEnable = false;
    fullscreenPipeDesc.colorFormat = VK_FORMAT_R8_UNORM;
    fullscreenPipeDesc.depthFormat = VK_FORMAT_UNDEFINED;
    fullscreenPipeDesc.vertexBindingStride = 0;
    fullscreenPipeDesc.overridePipelineLayout = bindless.PipelineLayout();

    m_impl->selectionEdgePipeline = pipeline.CreateGraphicsPipeline(fullscreenPipeDesc);
    if (m_impl->selectionEdgePipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create editor selection edge pipeline");
        return false;
    }

    fullscreenPipeDesc.fragmentShader = &m_impl->selectionCompositeFrag;
    fullscreenPipeDesc.colorFormat = kSceneHdrFormat;
    fullscreenPipeDesc.blend.blendEnable = true;
    fullscreenPipeDesc.blend.srcColorFactor = BlendFactor::SrcAlpha;
    fullscreenPipeDesc.blend.dstColorFactor = BlendFactor::OneMinusSrcAlpha;
    fullscreenPipeDesc.blend.colorBlendOp = BlendOp::Add;
    fullscreenPipeDesc.blend.srcAlphaFactor = BlendFactor::One;
    fullscreenPipeDesc.blend.dstAlphaFactor = BlendFactor::OneMinusSrcAlpha;
    fullscreenPipeDesc.blend.alphaBlendOp = BlendOp::Add;
    m_impl->selectionCompositePipeline = pipeline.CreateGraphicsPipeline(fullscreenPipeDesc);
    if (m_impl->selectionCompositePipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create editor selection composite pipeline");
        return false;
    }

    fullscreenPipeDesc.fragmentShader = &m_impl->deferredLightingFrag;
    fullscreenPipeDesc.colorFormat = kSceneHdrFormat;
    fullscreenPipeDesc.depthFormat = VK_FORMAT_UNDEFINED;
    fullscreenPipeDesc.blend.blendEnable = true;
    fullscreenPipeDesc.blend.srcColorFactor = BlendFactor::SrcAlpha;
    fullscreenPipeDesc.blend.dstColorFactor = BlendFactor::OneMinusSrcAlpha;
    fullscreenPipeDesc.blend.colorBlendOp = BlendOp::Add;
    fullscreenPipeDesc.blend.srcAlphaFactor = BlendFactor::One;
    fullscreenPipeDesc.blend.dstAlphaFactor = BlendFactor::OneMinusSrcAlpha;
    fullscreenPipeDesc.blend.alphaBlendOp = BlendOp::Add;
    m_impl->deferredLightingPipeline = pipeline.CreateGraphicsPipeline(fullscreenPipeDesc);
    if (m_impl->deferredLightingPipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create deferred lighting pipeline");
        return false;
    }

    fullscreenPipeDesc.fragmentShader = &m_impl->skyboxFrag;
    fullscreenPipeDesc.colorFormat = kSceneHdrFormat;
    fullscreenPipeDesc.depthFormat = VK_FORMAT_D32_SFLOAT;
    fullscreenPipeDesc.blend.blendEnable = false;
    m_impl->skyboxPipeline = pipeline.CreateGraphicsPipeline(fullscreenPipeDesc);
    if (m_impl->skyboxPipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create skybox pipeline");
        return false;
    }

    fullscreenPipeDesc.fragmentShader = &m_impl->depthDebugFrag;
    fullscreenPipeDesc.colorFormat = VK_FORMAT_R8_UNORM;
    fullscreenPipeDesc.depthFormat = VK_FORMAT_UNDEFINED;
    fullscreenPipeDesc.blend.blendEnable = false;
    m_impl->depthDebugPipeline = pipeline.CreateGraphicsPipeline(fullscreenPipeDesc);
    if (m_impl->depthDebugPipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create depth debug pipeline");
        return false;
    }

    fullscreenPipeDesc.fragmentShader = &m_impl->ssaoFrag;
    fullscreenPipeDesc.colorFormat = VK_FORMAT_R8_UNORM;
    fullscreenPipeDesc.depthFormat = VK_FORMAT_UNDEFINED;
    fullscreenPipeDesc.blend.blendEnable = false;
    m_impl->ssaoPipeline = pipeline.CreateGraphicsPipeline(fullscreenPipeDesc);
    if (m_impl->ssaoPipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create SSAO gather pipeline");
        return false;
    }

    fullscreenPipeDesc.fragmentShader = &m_impl->ssaoBlurFrag;
    m_impl->ssaoBlurPipeline = pipeline.CreateGraphicsPipeline(fullscreenPipeDesc);
    if (m_impl->ssaoBlurPipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create SSAO blur pipeline");
        return false;
    }

    fullscreenPipeDesc.fragmentShader = &m_impl->ssaoCompositeFrag;
    fullscreenPipeDesc.colorFormat = kSceneHdrFormat;
    fullscreenPipeDesc.depthFormat = VK_FORMAT_UNDEFINED;
    fullscreenPipeDesc.blend.blendEnable = true;
    fullscreenPipeDesc.blend.srcColorFactor = BlendFactor::SrcAlpha;
    fullscreenPipeDesc.blend.dstColorFactor = BlendFactor::OneMinusSrcAlpha;
    fullscreenPipeDesc.blend.colorBlendOp = BlendOp::Add;
    fullscreenPipeDesc.blend.srcAlphaFactor = BlendFactor::One;
    fullscreenPipeDesc.blend.dstAlphaFactor = BlendFactor::OneMinusSrcAlpha;
    fullscreenPipeDesc.blend.alphaBlendOp = BlendOp::Add;
    m_impl->ssaoCompositePipeline = pipeline.CreateGraphicsPipeline(fullscreenPipeDesc);
    if (m_impl->ssaoCompositePipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create SSAO composite pipeline");
        return false;
    }

    fullscreenPipeDesc.fragmentShader = &m_impl->bloomExtractFrag;
    fullscreenPipeDesc.colorFormat = kSceneHdrFormat;
    fullscreenPipeDesc.depthFormat = VK_FORMAT_UNDEFINED;
    fullscreenPipeDesc.blend.blendEnable = false;
    m_impl->bloomExtractPipeline = pipeline.CreateGraphicsPipeline(fullscreenPipeDesc);
    if (m_impl->bloomExtractPipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create Bloom extract pipeline");
        return false;
    }

    fullscreenPipeDesc.fragmentShader = &m_impl->bloomCompositeFrag;
    m_impl->bloomCompositePipeline = pipeline.CreateGraphicsPipeline(fullscreenPipeDesc);
    if (m_impl->bloomCompositePipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create Bloom composite pipeline");
        return false;
    }

    fullscreenPipeDesc.fragmentShader = &m_impl->fxaaFrag;
    fullscreenPipeDesc.colorFormat = kSceneHdrFormat;
    fullscreenPipeDesc.depthFormat = VK_FORMAT_UNDEFINED;
    fullscreenPipeDesc.blend.blendEnable = false;
    m_impl->fxaaPipeline = pipeline.CreateGraphicsPipeline(fullscreenPipeDesc);
    if (m_impl->fxaaPipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create FXAA pipeline");
        return false;
    }

    fullscreenPipeDesc.fragmentShader = &m_impl->taaFrag;
    fullscreenPipeDesc.colorFormat = kSceneHdrFormat;
    fullscreenPipeDesc.depthFormat = VK_FORMAT_UNDEFINED;
    fullscreenPipeDesc.blend.blendEnable = false;
    m_impl->taaPipeline = pipeline.CreateGraphicsPipeline(fullscreenPipeDesc);
    if (m_impl->taaPipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create TAA pipeline");
        return false;
    }

    fullscreenPipeDesc.fragmentShader = &m_impl->smaaEdgeFrag;
    fullscreenPipeDesc.colorFormat = VK_FORMAT_R8G8_UNORM;
    fullscreenPipeDesc.depthFormat = VK_FORMAT_UNDEFINED;
    fullscreenPipeDesc.blend.blendEnable = false;
    m_impl->smaaEdgePipeline = pipeline.CreateGraphicsPipeline(fullscreenPipeDesc);
    if (m_impl->smaaEdgePipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create SMAA edge pipeline");
        return false;
    }

    fullscreenPipeDesc.fragmentShader = &m_impl->smaaBlendFrag;
    fullscreenPipeDesc.colorFormat = VK_FORMAT_R8G8B8A8_UNORM;
    fullscreenPipeDesc.depthFormat = VK_FORMAT_UNDEFINED;
    fullscreenPipeDesc.blend.blendEnable = false;
    m_impl->smaaBlendPipeline = pipeline.CreateGraphicsPipeline(fullscreenPipeDesc);
    if (m_impl->smaaBlendPipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create SMAA blend pipeline");
        return false;
    }

    fullscreenPipeDesc.fragmentShader = &m_impl->smaaNeighborhoodFrag;
    fullscreenPipeDesc.colorFormat = kSceneHdrFormat;
    fullscreenPipeDesc.depthFormat = VK_FORMAT_UNDEFINED;
    fullscreenPipeDesc.blend.blendEnable = false;
    m_impl->smaaNeighborhoodPipeline = pipeline.CreateGraphicsPipeline(fullscreenPipeDesc);
    if (m_impl->smaaNeighborhoodPipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create SMAA neighborhood pipeline");
        return false;
    }

    fullscreenPipeDesc.fragmentShader = &m_impl->tonemapDisplayFrag;
    fullscreenPipeDesc.colorFormat = kDisplayLdrFormat;
    fullscreenPipeDesc.depthFormat = VK_FORMAT_UNDEFINED;
    fullscreenPipeDesc.blend.blendEnable = false;
    m_impl->tonemapDisplayPipeline = pipeline.CreateGraphicsPipeline(fullscreenPipeDesc);
    if (m_impl->tonemapDisplayPipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create tonemap display pipeline");
        return false;
    }

    GraphicsPipelineDesc editorBoundsPipeDesc{};
    editorBoundsPipeDesc.vertexShader = &m_impl->editorBoundsVert;
    editorBoundsPipeDesc.fragmentShader = &m_impl->editorBoundsFrag;
    editorBoundsPipeDesc.topology = PrimitiveTopology::LineList;
    editorBoundsPipeDesc.raster.cullMode = CullMode::None;
    editorBoundsPipeDesc.raster.frontFace = FrontFace::CounterClockwise;
    editorBoundsPipeDesc.raster.lineWidth = 1.0f;
    editorBoundsPipeDesc.depthStencil.depthTestEnable = true;
    editorBoundsPipeDesc.depthStencil.depthWriteEnable = false;
    editorBoundsPipeDesc.depthStencil.depthCompareOp = CompareOp::GreaterOrEqual;
    editorBoundsPipeDesc.blend.blendEnable = false;
    editorBoundsPipeDesc.colorFormat = kSceneHdrFormat;
    editorBoundsPipeDesc.depthFormat = VK_FORMAT_D32_SFLOAT;
    editorBoundsPipeDesc.vertexBindingStride = sizeof(EditorBoundsVertex);
    m_impl->editorBoundsPipeline = pipeline.CreateGraphicsPipeline(editorBoundsPipeDesc);
    if (m_impl->editorBoundsPipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create editor bounds pipeline");
        return false;
    }

    // ── Upload quad geometry and test texture via immediate submit ────────────

    vkResetCommandPool(device.Device(), m_impl->uploadCommandPool, 0);

    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool        = m_impl->uploadCommandPool;
    allocInfo.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = 1;

    VkCommandBuffer uploadCmd = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(device.Device(), &allocInfo, &uploadCmd) != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to allocate bindless upload command buffer");
        return false;
    }

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(uploadCmd, &beginInfo) != VK_SUCCESS)
    {
        vkFreeCommandBuffers(device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to begin bindless upload command buffer");
        return false;
    }

    // Quad vertex buffer
    m_impl->quadVertexBuffer = memory.CreateBufferWithData(
        kQuadVertices, sizeof(kQuadVertices),
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
        uploadCmd);

    // Quad index buffer
    m_impl->quadIndexBuffer = memory.CreateBufferWithData(
        kQuadIndices, sizeof(kQuadIndices),
        VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
        uploadCmd);

    // Test checkerboard texture (4×4 RGBA)
    m_impl->testTexture = memory.CreateImageWithData(
        kCheckerboardPixels, sizeof(kCheckerboardPixels),
        {4, 4, 1},
        VK_FORMAT_R8G8B8A8_SRGB,
        0, // usage flags — CreateImageWithData adds SAMPLED + TRANSFER_DST
        uploadCmd);

    if (vkEndCommandBuffer(uploadCmd) != VK_SUCCESS)
    {
        vkFreeCommandBuffers(device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
        if (m_impl->quadVertexBuffer.buffer != VK_NULL_HANDLE)
        {
            m_impl->memory.DestroyBuffer(m_impl->quadVertexBuffer);
            m_impl->quadVertexBuffer = {};
        }
        if (m_impl->quadIndexBuffer.buffer != VK_NULL_HANDLE)
        {
            m_impl->memory.DestroyBuffer(m_impl->quadIndexBuffer);
            m_impl->quadIndexBuffer = {};
        }
        if (m_impl->testTexture.image != VK_NULL_HANDLE)
        {
            m_impl->memory.DestroyImage(m_impl->testTexture);
            m_impl->testTexture = {};
        }
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to end bindless upload command buffer");
        return false;
    }

    VkSubmitInfo submitInfo{};
    submitInfo.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers    = &uploadCmd;
    if (vkQueueSubmit(device.GraphicsQueue(), 1, &submitInfo, VK_NULL_HANDLE) != VK_SUCCESS)
    {
        vkFreeCommandBuffers(device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
        if (m_impl->quadVertexBuffer.buffer != VK_NULL_HANDLE)
        {
            m_impl->memory.DestroyBuffer(m_impl->quadVertexBuffer);
            m_impl->quadVertexBuffer = {};
        }
        if (m_impl->quadIndexBuffer.buffer != VK_NULL_HANDLE)
        {
            m_impl->memory.DestroyBuffer(m_impl->quadIndexBuffer);
            m_impl->quadIndexBuffer = {};
        }
        if (m_impl->testTexture.image != VK_NULL_HANDLE)
        {
            m_impl->memory.DestroyImage(m_impl->testTexture);
            m_impl->testTexture = {};
        }
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to submit bindless upload command buffer");
        return false;
    }
    m_impl->WarnQueueWaitIdleDuringFrame("SetupBindlessDemo");
    vkQueueWaitIdle(device.GraphicsQueue());
    memory.FlushDeferredBufferDestroys();

    vkFreeCommandBuffers(device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);

    if (m_impl->quadVertexBuffer.buffer == VK_NULL_HANDLE ||
        m_impl->quadIndexBuffer.buffer  == VK_NULL_HANDLE ||
        m_impl->testTexture.image       == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to upload bindless demo resources");
        return false;
    }

    if (m_impl->proceduralGrassGenerateComp.module != VK_NULL_HANDLE)
    {
        DescriptorLayoutBinding computeBindings[10]{};
        for (u32 bindingIndex = 0u; bindingIndex < 5u; ++bindingIndex)
        {
            computeBindings[bindingIndex].binding = bindingIndex;
            computeBindings[bindingIndex].type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            computeBindings[bindingIndex].count = 1u;
            computeBindings[bindingIndex].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        for (u32 bindingIndex = 5u; bindingIndex < 10u; ++bindingIndex)
        {
            computeBindings[bindingIndex].binding = bindingIndex;
            computeBindings[bindingIndex].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            computeBindings[bindingIndex].count = 1u;
            computeBindings[bindingIndex].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        }

        m_impl->proceduralGrassComputeSetLayout = CreateDescriptorSetLayout(
            device.Device(),
            computeBindings,
            10u);

        if (m_impl->proceduralGrassComputeSetLayout != VK_NULL_HANDLE)
        {
            VkPushConstantRange pushRange{};
            pushRange.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
            pushRange.offset = 0u;
            pushRange.size = sizeof(ProceduralGrassComputePushConstants);

            VkPipelineLayoutCreateInfo layoutInfo{};
            layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
            layoutInfo.setLayoutCount = 1u;
            layoutInfo.pSetLayouts = &m_impl->proceduralGrassComputeSetLayout;
            layoutInfo.pushConstantRangeCount = 1u;
            layoutInfo.pPushConstantRanges = &pushRange;

            if (vkCreatePipelineLayout(
                device.Device(),
                &layoutInfo,
                nullptr,
                &m_impl->proceduralGrassComputePipelineLayout) == VK_SUCCESS)
            {
                VkComputePipelineCreateInfo computeInfo{};
                computeInfo.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
                computeInfo.layout = m_impl->proceduralGrassComputePipelineLayout;
                computeInfo.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
                computeInfo.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
                computeInfo.stage.module = m_impl->proceduralGrassGenerateComp.module;
                computeInfo.stage.pName = "main";

                if (vkCreateComputePipelines(
                    device.Device(),
                    VK_NULL_HANDLE,
                    1u,
                    &computeInfo,
                    nullptr,
                    &m_impl->proceduralGrassComputePipeline) != VK_SUCCESS)
                {
                    GEN_LOG_ERROR(
                        Core::Log::Category::Renderer,
                        "Failed to create procedural grass compute pipeline (check scalarBlockLayout/descriptor support).");
                    vkDestroyPipelineLayout(device.Device(), m_impl->proceduralGrassComputePipelineLayout, nullptr);
                    m_impl->proceduralGrassComputePipelineLayout = VK_NULL_HANDLE;
                }
            }
            else
            {
                GEN_LOG_ERROR(
                    Core::Log::Category::Renderer,
                    "Failed to create procedural grass compute pipeline layout.");
                vkDestroyDescriptorSetLayout(device.Device(), m_impl->proceduralGrassComputeSetLayout, nullptr);
                m_impl->proceduralGrassComputeSetLayout = VK_NULL_HANDLE;
            }
        }
        else
        {
            GEN_LOG_ERROR(
                Core::Log::Category::Renderer,
                "Failed to create procedural grass compute descriptor set layout.");
        }
    }

    // ── Register test texture in bindless system ─────────────────────────────

    const u32 texSlot = bindless.RegisterTexture(
        m_impl->testTexture.view,
        VK_NULL_HANDLE,   // uses bindless default linear sampler
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    if (texSlot == kInvalidIndex)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to register test texture");
        return false;
    }

    // ── Populate per-frame SSBO data ──────────────────────────────────────────

    // Identity MVP + identity model at slot 0
    GpuTransform identity{};
    identity.mvp[0]  = 1.0f; identity.mvp[5]  = 1.0f;
    identity.mvp[10] = 1.0f; identity.mvp[15] = 1.0f;
    identity.model[0]  = 1.0f; identity.model[5]  = 1.0f;
    identity.model[10] = 1.0f; identity.model[15] = 1.0f;
    identity.windPhase = 0.0f;
    identity.windStrength = 1.0f;
    identity.windDirOffset = 0.0f;
    identity.windPad0 = 0.0f;
    identity.windTime = 0.0f;
    identity.windSpeed = 1.0f;
    identity.windGlobalStrength = 1.0f;
    identity.windEnabled = 0.0f;
    identity.windDirection[0] = 1.0f;
    identity.windDirection[1] = 0.0f;
    identity.windPad1[0] = 0.0f;
    identity.windPad1[1] = 0.0f;

    // White material pointing at the test texture (slot 0)
    GpuMaterial mat{};
    mat.textureIndex  = texSlot;
    mat.baseColor[0]  = 1.0f;
    mat.baseColor[1]  = 1.0f;
    mat.baseColor[2]  = 1.0f;
    mat.baseColor[3]  = 1.0f;
    mat.materialType  = 0;
    mat.roughness     = 0.5f;
    mat.specular      = 0.5f;
    mat.metallic      = 0.0f;
    mat.alphaType     = 0;
    mat.alphaCutoff   = 0.5f;
    mat.uvType        = 0u;
    mat.uvTiling[0]   = 1.0f;
    mat.uvTiling[1]   = 1.0f;
    mat.uvOffset[0]   = 0.0f;
    mat.uvOffset[1]   = 0.0f;
    mat.uvScrollSpeed[0] = 0.0f;
    mat.uvScrollSpeed[1] = 0.0f;
    mat.uvRotationSpeed = 0.0f;
    mat.windAmplitude = 0.04f;
    mat.windFrequency = 1.0f;
    mat.windStiffness = 0.35f;
    mat.emissiveColor[0] = 0.0f;
    mat.emissiveColor[1] = 0.0f;
    mat.emissiveColor[2] = 0.0f;
    mat.emissiveColor[3] = 1.0f;
    mat.emissiveTextureIndex = kInvalidIndex;
    mat.windEnabled = 0u;
    mat.windDistributionType = 0u;
    mat.windGustStrength = 0.20f;
    mat.foliageGradientEnabled = 0u;
    mat.foliageAlbedoInfluence = 1.0f;
    mat.foliageGradientPadding[0] = 0u;
    mat.foliageGradientPadding[1] = 0u;
    mat.foliageRootColor[0] = 0.20f;
    mat.foliageRootColor[1] = 0.25f;
    mat.foliageRootColor[2] = 0.05f;
    mat.foliageRootColor[3] = 1.0f;
    mat.foliageTipColor[0] = 0.55f;
    mat.foliageTipColor[1] = 0.65f;
    mat.foliageTipColor[2] = 0.12f;
    mat.foliageTipColor[3] = 1.0f;
    mat.foliageGradientStrength = 1.0f;
    mat.foliageGradientPad[0] = 0.0f;
    mat.foliageGradientPad[1] = 0.0f;
    mat.foliageGradientPad[2] = 0.0f;

    for (u32 i = 0; i < kMaxFramesInFlight; ++i)
    {
        bindless.UpdateTransforms(i, &identity, 1);
        bindless.UpdateMaterials(i, &mat, 1);
    }

    m_impl->bindlessReady = true;
    GEN_LOG_INFO(Core::Log::Category::Renderer, "Bindless demo setup complete (Phase 8). Textured quad ready.");
    return true;
}

void Renderer::TeardownBindlessDemo()
{
    if (m_impl == nullptr) { return; }

    m_impl->bindlessReady = false;

    for (u32 i = 0; i < m_impl->bindlessStridePipelineCount; ++i)
    {
        auto& entry = m_impl->bindlessStridePipelines[i];
        if (!entry.valid)
        {
            continue;
        }

        m_impl->pipeline.DestroyPipeline(entry.pipeline);
        entry = {};
    }
    m_impl->bindlessStridePipelineCount = 0;

    for (u32 i = 0; i < m_impl->terrainStridePipelineCount; ++i)
    {
        auto& entry = m_impl->terrainStridePipelines[i];
        if (!entry.valid)
        {
            continue;
        }

        m_impl->pipeline.DestroyPipeline(entry.pipeline);
        entry = {};
    }
    m_impl->terrainStridePipelineCount = 0;

    for (u32 i = 0; i < m_impl->gbufferStridePipelineCount; ++i)
    {
        auto& entry = m_impl->gbufferStridePipelines[i];
        if (!entry.valid)
        {
            continue;
        }

        m_impl->pipeline.DestroyPipeline(entry.pipeline);
        entry = {};
    }
    m_impl->gbufferStridePipelineCount = 0;

    for (u32 i = 0; i < m_impl->grassBindlessStridePipelineCount; ++i)
    {
        auto& entry = m_impl->grassBindlessStridePipelines[i];
        if (!entry.valid)
        {
            continue;
        }

        m_impl->pipeline.DestroyPipeline(entry.pipeline);
        entry = {};
    }
    m_impl->grassBindlessStridePipelineCount = 0;

    for (u32 i = 0; i < m_impl->grassGbufferStridePipelineCount; ++i)
    {
        auto& entry = m_impl->grassGbufferStridePipelines[i];
        if (!entry.valid)
        {
            continue;
        }

        m_impl->pipeline.DestroyPipeline(entry.pipeline);
        entry = {};
    }
    m_impl->grassGbufferStridePipelineCount = 0;

    for (u32 i = 0; i < m_impl->grassShadowStridePipelineCount; ++i)
    {
        auto& entry = m_impl->grassShadowStridePipelines[i];
        if (!entry.valid)
        {
            continue;
        }

        m_impl->pipeline.DestroyPipeline(entry.pipeline);
        entry = {};
    }
    m_impl->grassShadowStridePipelineCount = 0;

    for (u32 i = 0; i < m_impl->selectionIdStridePipelineCount; ++i)
    {
        auto& entry = m_impl->selectionIdStridePipelines[i];
        if (!entry.valid)
        {
            continue;
        }

        m_impl->pipeline.DestroyPipeline(entry.pipeline);
        entry = {};
    }
    m_impl->selectionIdStridePipelineCount = 0;

    for (u32 i = 0; i < m_impl->selectionMaskStridePipelineCount; ++i)
    {
        auto& entry = m_impl->selectionMaskStridePipelines[i];
        if (!entry.valid)
        {
            continue;
        }

        m_impl->pipeline.DestroyPipeline(entry.pipeline);
        entry = {};
    }
    m_impl->selectionMaskStridePipelineCount = 0;

    for (u32 i = 0; i < m_impl->runtimeTextureCount; ++i)
    {
        auto& entry = m_impl->runtimeTextures[i];
        if (!entry.valid)
        {
            continue;
        }

        if (entry.imguiDesc != VK_NULL_HANDLE)
        {
            if (m_impl->imguiInitialized)
            {
                ImGui_ImplVulkan_RemoveTexture(entry.imguiDesc);
            }
            entry.imguiDesc = VK_NULL_HANDLE;
        }
        if (entry.textureIndex != kInvalidIndex)
        {
            m_impl->bindless.UnregisterTexture(entry.textureIndex);
        }
        if (entry.image.image != VK_NULL_HANDLE)
        {
            m_impl->memory.DestroyImage(entry.image);
        }
        entry = {};
    }
    m_impl->runtimeTextureCount = 0;

    if (m_impl->testTexture.image != VK_NULL_HANDLE)
    {
        m_impl->memory.DestroyImage(m_impl->testTexture);
    }
    if (m_impl->quadIndexBuffer.buffer != VK_NULL_HANDLE)
    {
        m_impl->memory.DestroyBuffer(m_impl->quadIndexBuffer);
    }
    if (m_impl->quadVertexBuffer.buffer != VK_NULL_HANDLE)
    {
        m_impl->memory.DestroyBuffer(m_impl->quadVertexBuffer);
    }
    for (u32 primitiveIndex = 0; primitiveIndex < kEditorWirePrimitiveCount; ++primitiveIndex)
    {
        if (m_impl->editorWireIndexBuffers[primitiveIndex].buffer != VK_NULL_HANDLE)
        {
            m_impl->memory.DestroyBuffer(m_impl->editorWireIndexBuffers[primitiveIndex]);
        }
        if (m_impl->editorWireVertexBuffers[primitiveIndex].buffer != VK_NULL_HANDLE)
        {
            m_impl->memory.DestroyBuffer(m_impl->editorWireVertexBuffers[primitiveIndex]);
        }
        m_impl->editorWireIndexBuffers[primitiveIndex] = {};
        m_impl->editorWireVertexBuffers[primitiveIndex] = {};
        m_impl->editorWireIndexCount[primitiveIndex] = 0;
        m_impl->editorWireReady[primitiveIndex] = false;
    }

    // bindlessPipeline.layout is VK_NULL_HANDLE (externally owned by VulkanBindless).
    // DestroyPipeline checks the layout field before destroying, so it is safe to call:
    // it destroys the VkPipeline, removes it from the cached list, and skips the layout.
    m_impl->pipeline.DestroyPipeline(m_impl->bindlessPipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->bindlessSkinnedPipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->terrainPipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->bindlessWirePipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->bindlessRefractionPipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->bindlessRefractionSkinnedPipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->bindlessTransparentPipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->bindlessTransparentSkinnedPipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->gbufferPipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->gbufferSkinnedPipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->deferredLightingPipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->deferredMsaaResolvePipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->selectionIdPipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->selectionIdSkinnedPipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->selectionMaskPipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->selectionMaskSkinnedPipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->selectionEdgePipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->selectionCompositePipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->skyboxPipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->depthDebugPipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->ssaoPipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->ssaoBlurPipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->ssaoCompositePipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->bloomExtractPipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->bloomCompositePipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->tonemapDisplayPipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->fxaaPipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->taaPipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->smaaEdgePipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->smaaBlendPipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->smaaNeighborhoodPipeline);
    m_impl->pipeline.DestroyPipeline(m_impl->editorBoundsPipeline);

    for (u32 i = 0; i < m_impl->bindlessRefractionStridePipelineCount; ++i)
    {
        auto& entry = m_impl->bindlessRefractionStridePipelines[i];
        if (entry.valid)
        {
            m_impl->pipeline.DestroyPipeline(entry.pipeline);
            entry = {};
        }
    }
    m_impl->bindlessRefractionStridePipelineCount = 0;

    for (u32 i = 0; i < m_impl->bindlessTransparentStridePipelineCount; ++i)
    {
        auto& entry = m_impl->bindlessTransparentStridePipelines[i];
        if (entry.valid)
        {
            m_impl->pipeline.DestroyPipeline(entry.pipeline);
            entry = {};
        }
    }
    m_impl->bindlessTransparentStridePipelineCount = 0;

    if (m_impl->deferredMsaaResolvePipelineLayout != VK_NULL_HANDLE)
    {
        vkDestroyPipelineLayout(m_impl->device.Device(), m_impl->deferredMsaaResolvePipelineLayout, nullptr);
        m_impl->deferredMsaaResolvePipelineLayout = VK_NULL_HANDLE;
    }
    m_impl->deferredMsaaResolveSet = VK_NULL_HANDLE;
    m_impl->deferredMsaaResolveDescriptorPool.Shutdown();
    if (m_impl->deferredMsaaResolveSetLayout != VK_NULL_HANDLE)
    {
        vkDestroyDescriptorSetLayout(m_impl->device.Device(), m_impl->deferredMsaaResolveSetLayout, nullptr);
        m_impl->deferredMsaaResolveSetLayout = VK_NULL_HANDLE;
    }
    m_impl->deferredMsaaResolveReady = false;

    if (m_impl->proceduralGrassComputePipeline != VK_NULL_HANDLE)
    {
        vkDestroyPipeline(m_impl->device.Device(), m_impl->proceduralGrassComputePipeline, nullptr);
        m_impl->proceduralGrassComputePipeline = VK_NULL_HANDLE;
    }
    if (m_impl->proceduralGrassComputePipelineLayout != VK_NULL_HANDLE)
    {
        vkDestroyPipelineLayout(m_impl->device.Device(), m_impl->proceduralGrassComputePipelineLayout, nullptr);
        m_impl->proceduralGrassComputePipelineLayout = VK_NULL_HANDLE;
    }
    m_impl->proceduralGrassComputeDescriptorPool.Shutdown();
    if (m_impl->proceduralGrassComputeSetLayout != VK_NULL_HANDLE)
    {
        vkDestroyDescriptorSetLayout(m_impl->device.Device(), m_impl->proceduralGrassComputeSetLayout, nullptr);
        m_impl->proceduralGrassComputeSetLayout = VK_NULL_HANDLE;
    }

    m_impl->shader.DestroyShader(m_impl->editorBoundsFrag);
    m_impl->shader.DestroyShader(m_impl->editorBoundsVert);
    m_impl->shader.DestroyShader(m_impl->selectionCompositeFrag);
    m_impl->shader.DestroyShader(m_impl->selectionEdgeFrag);
    m_impl->shader.DestroyShader(m_impl->ssaoCompositeFrag);
    m_impl->shader.DestroyShader(m_impl->ssaoBlurFrag);
    m_impl->shader.DestroyShader(m_impl->ssaoFrag);
    m_impl->shader.DestroyShader(m_impl->bloomCompositeFrag);
    m_impl->shader.DestroyShader(m_impl->bloomExtractFrag);
    m_impl->shader.DestroyShader(m_impl->tonemapDisplayFrag);
    m_impl->shader.DestroyShader(m_impl->fxaaFrag);
    m_impl->shader.DestroyShader(m_impl->taaFrag);
    m_impl->shader.DestroyShader(m_impl->smaaEdgeFrag);
    m_impl->shader.DestroyShader(m_impl->smaaBlendFrag);
    m_impl->shader.DestroyShader(m_impl->smaaNeighborhoodFrag);
    m_impl->shader.DestroyShader(m_impl->depthDebugFrag);
    m_impl->shader.DestroyShader(m_impl->skyboxFrag);
    m_impl->shader.DestroyShader(m_impl->fullscreenTriVert);
    m_impl->shader.DestroyShader(m_impl->selectionMaskFrag);
    m_impl->shader.DestroyShader(m_impl->selectionMaskVert);
    m_impl->shader.DestroyShader(m_impl->selectionIdFrag);
    m_impl->shader.DestroyShader(m_impl->transparentRefractionFrag);
    m_impl->shader.DestroyShader(m_impl->deferredLightingFrag);
    m_impl->shader.DestroyShader(m_impl->deferredMsaaResolveFrag);
    m_impl->shader.DestroyShader(m_impl->gbufferFrag);
    m_impl->shader.DestroyShader(m_impl->terrainFrag);
    m_impl->shader.DestroyShader(m_impl->terrainVert);
    m_impl->shader.DestroyShader(m_impl->bindlessSkinnedVert);
    m_impl->shader.DestroyShader(m_impl->bindlessFrag);
    m_impl->shader.DestroyShader(m_impl->bindlessVert);
    m_impl->shader.DestroyShader(m_impl->grassBindlessVert);
    m_impl->shader.DestroyShader(m_impl->grassShadowVert);
    m_impl->shader.DestroyShader(m_impl->proceduralGrassGenerateComp);

    if (m_impl->grassBindlessPipeline.pipeline != VK_NULL_HANDLE)
    {
        m_impl->pipeline.DestroyPipeline(m_impl->grassBindlessPipeline);
    }
    if (m_impl->grassGbufferPipeline.pipeline != VK_NULL_HANDLE)
    {
        m_impl->pipeline.DestroyPipeline(m_impl->grassGbufferPipeline);
    }
}

bool Renderer::RegisterRuntimeTextureRgba8(Span<const u8> rgbaPixels,
                                           u32 width,
                                           u32 height,
                                           u32& outTextureIndex,
                                           bool useSrgbFormat)
{
    outTextureIndex = 0;

    if (m_impl == nullptr || !m_impl->bindlessReady || width == 0 || height == 0)
    {
        return false;
    }

    const usize requiredBytes = static_cast<usize>(width) * static_cast<usize>(height) * 4u;
    if (rgbaPixels.Size() < requiredBytes)
    {
        return false;
    }

    if (m_impl->runtimeTextureCount >= kMaxRuntimeTextures)
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
                     "Runtime texture limit reached (%u)",
                     kMaxRuntimeTextures);
        return false;
    }

    vkResetCommandPool(m_impl->device.Device(), m_impl->uploadCommandPool, 0);

    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool        = m_impl->uploadCommandPool;
    allocInfo.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = 1;

    VkCommandBuffer uploadCmd = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(m_impl->device.Device(), &allocInfo, &uploadCmd) != VK_SUCCESS)
    {
        return false;
    }

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(uploadCmd, &beginInfo) != VK_SUCCESS)
    {
        vkFreeCommandBuffers(m_impl->device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
        return false;
    }

    const VkFormat runtimeFormat = useSrgbFormat ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;

    VulkanImage image = m_impl->memory.CreateImageWithData(
        rgbaPixels.Data(),
        requiredBytes,
        { width, height, 1 },
        runtimeFormat,
        0,
        uploadCmd);

    if (vkEndCommandBuffer(uploadCmd) != VK_SUCCESS)
    {
        vkFreeCommandBuffers(m_impl->device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
        if (image.image != VK_NULL_HANDLE)
        {
            m_impl->memory.DestroyImage(image);
        }
        return false;
    }

    VkSubmitInfo submitInfo{};
    submitInfo.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers    = &uploadCmd;
    if (vkQueueSubmit(m_impl->device.GraphicsQueue(), 1, &submitInfo, VK_NULL_HANDLE) != VK_SUCCESS)
    {
        vkFreeCommandBuffers(m_impl->device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
        if (image.image != VK_NULL_HANDLE)
        {
            m_impl->memory.DestroyImage(image);
        }
        return false;
    }

    m_impl->WarnQueueWaitIdleDuringFrame("CreateRuntimeTextureRgba8");
    vkQueueWaitIdle(m_impl->device.GraphicsQueue());
    m_impl->memory.FlushDeferredBufferDestroys();
    vkFreeCommandBuffers(m_impl->device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);

    if (image.image == VK_NULL_HANDLE)
    {
        return false;
    }

    const u32 textureSlot = m_impl->bindless.RegisterTexture(
        image.view,
        VK_NULL_HANDLE,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    if (textureSlot == kInvalidIndex)
    {
        m_impl->memory.DestroyImage(image);
        return false;
    }

    auto& entry = m_impl->runtimeTextures[m_impl->runtimeTextureCount++];
    entry.image = image;
    entry.textureIndex = textureSlot;
    entry.valid = true;

    outTextureIndex = textureSlot;
    return true;
}

bool Renderer::UpdateRuntimeTextureRegionRgba8(u32 textureIndex,
                                               Span<const u8> rgbaPixels,
                                               u32 x,
                                               u32 y,
                                               u32 width,
                                               u32 height)
{
    if (m_impl == nullptr
        || !m_impl->bindlessReady
        || textureIndex == kInvalidIndex
        || width == 0
        || height == 0)
    {
        return false;
    }

    const usize requiredBytes = static_cast<usize>(width) * static_cast<usize>(height) * 4u;
    if (rgbaPixels.Size() < requiredBytes)
    {
        return false;
    }

    Impl::RuntimeTextureEntry* entry = nullptr;
    for (u32 i = 0; i < m_impl->runtimeTextureCount; ++i)
    {
        Impl::RuntimeTextureEntry& candidate = m_impl->runtimeTextures[i];
        if (candidate.valid && candidate.textureIndex == textureIndex)
        {
            entry = &candidate;
            break;
        }
    }

    if (entry == nullptr)
    {
        return false;
    }

    if (entry->image.image == VK_NULL_HANDLE || entry->image.view == VK_NULL_HANDLE)
    {
        return false;
    }

    const u32 textureWidth = entry->image.extent.width;
    const u32 textureHeight = entry->image.extent.height;
    if (x >= textureWidth
        || y >= textureHeight
        || width > (textureWidth - x)
        || height > (textureHeight - y))
    {
        return false;
    }

    VulkanBuffer staging = m_impl->memory.CreateBuffer(
        requiredBytes,
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        MemoryLocation::HostVisible);
    if (staging.buffer == VK_NULL_HANDLE || staging.mappedData == nullptr)
    {
        if (staging.buffer != VK_NULL_HANDLE)
        {
            m_impl->memory.DestroyBuffer(staging);
        }
        return false;
    }
    std::memcpy(staging.mappedData, rgbaPixels.Data(), requiredBytes);

    vkResetCommandPool(m_impl->device.Device(), m_impl->uploadCommandPool, 0);

    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool        = m_impl->uploadCommandPool;
    allocInfo.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = 1;

    VkCommandBuffer uploadCmd = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(m_impl->device.Device(), &allocInfo, &uploadCmd) != VK_SUCCESS)
    {
        m_impl->memory.DestroyBuffer(staging);
        return false;
    }

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(uploadCmd, &beginInfo) != VK_SUCCESS)
    {
        vkFreeCommandBuffers(m_impl->device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
        m_impl->memory.DestroyBuffer(staging);
        return false;
    }

    const VkPipelineStageFlags2 shaderReadStages =
        VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT
        | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT
        | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;

    VulkanMemory::TransitionImageLayout(
        uploadCmd,
        entry->image.image,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        shaderReadStages,
        VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
        VK_PIPELINE_STAGE_2_COPY_BIT,
        VK_ACCESS_2_TRANSFER_WRITE_BIT);

    VkBufferImageCopy region{};
    region.bufferOffset = 0;
    region.bufferRowLength = 0;
    region.bufferImageHeight = 0;
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.mipLevel = 0;
    region.imageSubresource.baseArrayLayer = 0;
    region.imageSubresource.layerCount = 1;
    region.imageOffset =
    {
        static_cast<i32>(x),
        static_cast<i32>(y),
        0
    };
    region.imageExtent = { width, height, 1u };

    vkCmdCopyBufferToImage(
        uploadCmd,
        staging.buffer,
        entry->image.image,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        1,
        &region);

    VulkanMemory::TransitionImageLayout(
        uploadCmd,
        entry->image.image,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        VK_PIPELINE_STAGE_2_COPY_BIT,
        VK_ACCESS_2_TRANSFER_WRITE_BIT,
        shaderReadStages,
        VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

    if (vkEndCommandBuffer(uploadCmd) != VK_SUCCESS)
    {
        vkFreeCommandBuffers(m_impl->device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
        m_impl->memory.DestroyBuffer(staging);
        return false;
    }

    VkSubmitInfo submitInfo{};
    submitInfo.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers    = &uploadCmd;
    if (vkQueueSubmit(m_impl->device.GraphicsQueue(), 1, &submitInfo, VK_NULL_HANDLE) != VK_SUCCESS)
    {
        vkFreeCommandBuffers(m_impl->device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
        m_impl->memory.DestroyBuffer(staging);
        return false;
    }

    m_impl->WarnQueueWaitIdleDuringFrame("UpdateRuntimeTextureRegionRgba8");
    vkQueueWaitIdle(m_impl->device.GraphicsQueue());
    m_impl->memory.FlushDeferredBufferDestroys();
    vkFreeCommandBuffers(m_impl->device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
    m_impl->memory.DestroyBuffer(staging);
    return true;
}

bool Renderer::UpdateRuntimeTextureRgba8(u32 textureIndex,
                                         Span<const u8> rgbaPixels,
                                         u32 width,
                                         u32 height)
{
    if (m_impl == nullptr
        || !m_impl->bindlessReady
        || textureIndex == kInvalidIndex
        || width == 0
        || height == 0)
    {
        return false;
    }

    const usize requiredBytes = static_cast<usize>(width) * static_cast<usize>(height) * 4u;
    if (rgbaPixels.Size() < requiredBytes)
    {
        return false;
    }

    Impl::RuntimeTextureEntry* entry = nullptr;
    for (u32 i = 0; i < m_impl->runtimeTextureCount; ++i)
    {
        Impl::RuntimeTextureEntry& candidate = m_impl->runtimeTextures[i];
        if (candidate.valid && candidate.textureIndex == textureIndex)
        {
            entry = &candidate;
            break;
        }
    }

    if (entry == nullptr)
    {
        return false;
    }

    if (entry->image.extent.width == width && entry->image.extent.height == height)
    {
        return UpdateRuntimeTextureRegionRgba8(textureIndex, rgbaPixels, 0u, 0u, width, height);
    }

    vkResetCommandPool(m_impl->device.Device(), m_impl->uploadCommandPool, 0);

    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool        = m_impl->uploadCommandPool;
    allocInfo.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = 1;

    VkCommandBuffer uploadCmd = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(m_impl->device.Device(), &allocInfo, &uploadCmd) != VK_SUCCESS)
    {
        return false;
    }

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(uploadCmd, &beginInfo) != VK_SUCCESS)
    {
        vkFreeCommandBuffers(m_impl->device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
        return false;
    }

    const VkFormat runtimeFormat =
        entry->image.format != VK_FORMAT_UNDEFINED ? entry->image.format : VK_FORMAT_R8G8B8A8_UNORM;
    VulkanImage image = m_impl->memory.CreateImageWithData(
        rgbaPixels.Data(),
        requiredBytes,
        { width, height, 1 },
        runtimeFormat,
        0,
        uploadCmd);

    if (vkEndCommandBuffer(uploadCmd) != VK_SUCCESS)
    {
        vkFreeCommandBuffers(m_impl->device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
        if (image.image != VK_NULL_HANDLE)
        {
            m_impl->memory.DestroyImage(image);
        }
        return false;
    }

    VkSubmitInfo submitInfo{};
    submitInfo.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers    = &uploadCmd;
    if (vkQueueSubmit(m_impl->device.GraphicsQueue(), 1, &submitInfo, VK_NULL_HANDLE) != VK_SUCCESS)
    {
        vkFreeCommandBuffers(m_impl->device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
        if (image.image != VK_NULL_HANDLE)
        {
            m_impl->memory.DestroyImage(image);
        }
        return false;
    }

    m_impl->WarnQueueWaitIdleDuringFrame("UpdateRuntimeTextureRgba8");
    vkQueueWaitIdle(m_impl->device.GraphicsQueue());
    m_impl->memory.FlushDeferredBufferDestroys();
    vkFreeCommandBuffers(m_impl->device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);

    if (image.image == VK_NULL_HANDLE || image.view == VK_NULL_HANDLE)
    {
        if (image.image != VK_NULL_HANDLE)
        {
            m_impl->memory.DestroyImage(image);
        }
        return false;
    }

    m_impl->bindless.UpdateTexture(
        textureIndex,
        image.view,
        VK_NULL_HANDLE,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    if (entry->imguiDesc != VK_NULL_HANDLE)
    {
        if (m_impl->imguiInitialized)
        {
            ImGui_ImplVulkan_RemoveTexture(entry->imguiDesc);
        }
        entry->imguiDesc = VK_NULL_HANDLE;

        if (m_impl->imguiInitialized && m_impl->viewportSampler != VK_NULL_HANDLE)
        {
            entry->imguiDesc = ImGui_ImplVulkan_AddTexture(
                m_impl->viewportSampler,
                image.view,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            if (entry->imguiDesc == VK_NULL_HANDLE)
            {
                GEN_LOG_WARN(
                    Core::Log::Category::Renderer,
                    "[RuntimeTexture] Failed to refresh ImGui descriptor for texture index %u",
                    textureIndex);
            }
        }
    }

    if (entry->image.image != VK_NULL_HANDLE)
    {
        m_impl->memory.DestroyImage(entry->image);
    }

    entry->image = image;
    entry->textureIndex = textureIndex;
    entry->valid = true;
    return true;
}

bool Renderer::RegisterRuntimeTextureR16Snorm(Span<const i16> snormPixels,
                                              u32 width,
                                              u32 height,
                                              u32& outTextureIndex)
{
    outTextureIndex = 0;

    if (m_impl == nullptr || !m_impl->bindlessReady || width == 0 || height == 0)
    {
        return false;
    }

    const usize requiredElements = static_cast<usize>(width) * static_cast<usize>(height);
    if (snormPixels.Size() < requiredElements)
    {
        return false;
    }

    if (m_impl->runtimeTextureCount >= kMaxRuntimeTextures)
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
                     "Runtime texture limit reached (%u)",
                     kMaxRuntimeTextures);
        return false;
    }

    vkResetCommandPool(m_impl->device.Device(), m_impl->uploadCommandPool, 0);

    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool        = m_impl->uploadCommandPool;
    allocInfo.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = 1;

    VkCommandBuffer uploadCmd = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(m_impl->device.Device(), &allocInfo, &uploadCmd) != VK_SUCCESS)
    {
        return false;
    }

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(uploadCmd, &beginInfo) != VK_SUCCESS)
    {
        vkFreeCommandBuffers(m_impl->device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
        return false;
    }

    const VkDeviceSize requiredBytes = static_cast<VkDeviceSize>(requiredElements * sizeof(i16));
    VulkanImage image = m_impl->memory.CreateImageWithData(
        snormPixels.Data(),
        requiredBytes,
        { width, height, 1 },
        VK_FORMAT_R16_SNORM,
        0,
        uploadCmd);

    if (vkEndCommandBuffer(uploadCmd) != VK_SUCCESS)
    {
        vkFreeCommandBuffers(m_impl->device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
        if (image.image != VK_NULL_HANDLE)
        {
            m_impl->memory.DestroyImage(image);
        }
        return false;
    }

    VkSubmitInfo submitInfo{};
    submitInfo.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers    = &uploadCmd;
    if (vkQueueSubmit(m_impl->device.GraphicsQueue(), 1, &submitInfo, VK_NULL_HANDLE) != VK_SUCCESS)
    {
        vkFreeCommandBuffers(m_impl->device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
        if (image.image != VK_NULL_HANDLE)
        {
            m_impl->memory.DestroyImage(image);
        }
        return false;
    }

    m_impl->WarnQueueWaitIdleDuringFrame("CreateRuntimeTextureR16Snorm");
    vkQueueWaitIdle(m_impl->device.GraphicsQueue());
    m_impl->memory.FlushDeferredBufferDestroys();
    vkFreeCommandBuffers(m_impl->device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);

    if (image.image == VK_NULL_HANDLE)
    {
        return false;
    }

    const u32 textureSlot = m_impl->bindless.RegisterTexture(
        image.view,
        VK_NULL_HANDLE,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    if (textureSlot == kInvalidIndex)
    {
        m_impl->memory.DestroyImage(image);
        return false;
    }

    auto& entry = m_impl->runtimeTextures[m_impl->runtimeTextureCount++];
    entry.image = image;
    entry.textureIndex = textureSlot;
    entry.valid = true;

    outTextureIndex = textureSlot;
    return true;
}

bool Renderer::UpdateRuntimeTextureRegionR16Snorm(u32 textureIndex,
                                                  Span<const i16> snormPixels,
                                                  u32 x,
                                                  u32 y,
                                                  u32 width,
                                                  u32 height)
{
    if (m_impl == nullptr
        || !m_impl->bindlessReady
        || textureIndex == kInvalidIndex
        || width == 0
        || height == 0)
    {
        return false;
    }

    const usize requiredElements = static_cast<usize>(width) * static_cast<usize>(height);
    if (snormPixels.Size() < requiredElements)
    {
        return false;
    }

    Impl::RuntimeTextureEntry* entry = nullptr;
    for (u32 i = 0; i < m_impl->runtimeTextureCount; ++i)
    {
        Impl::RuntimeTextureEntry& candidate = m_impl->runtimeTextures[i];
        if (candidate.valid && candidate.textureIndex == textureIndex)
        {
            entry = &candidate;
            break;
        }
    }

    if (entry == nullptr)
    {
        return false;
    }

    if (entry->image.image == VK_NULL_HANDLE || entry->image.view == VK_NULL_HANDLE)
    {
        return false;
    }

    if (entry->image.format != VK_FORMAT_R16_SNORM)
    {
        return false;
    }

    const u32 textureWidth = entry->image.extent.width;
    const u32 textureHeight = entry->image.extent.height;
    if (x >= textureWidth
        || y >= textureHeight
        || width > (textureWidth - x)
        || height > (textureHeight - y))
    {
        return false;
    }

    const VkDeviceSize requiredBytes = static_cast<VkDeviceSize>(requiredElements * sizeof(i16));
    VulkanBuffer staging = m_impl->memory.CreateBuffer(
        requiredBytes,
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        MemoryLocation::HostVisible);
    if (staging.buffer == VK_NULL_HANDLE || staging.mappedData == nullptr)
    {
        if (staging.buffer != VK_NULL_HANDLE)
        {
            m_impl->memory.DestroyBuffer(staging);
        }
        return false;
    }
    std::memcpy(staging.mappedData, snormPixels.Data(), static_cast<usize>(requiredBytes));

    vkResetCommandPool(m_impl->device.Device(), m_impl->uploadCommandPool, 0);

    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool        = m_impl->uploadCommandPool;
    allocInfo.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = 1;

    VkCommandBuffer uploadCmd = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(m_impl->device.Device(), &allocInfo, &uploadCmd) != VK_SUCCESS)
    {
        m_impl->memory.DestroyBuffer(staging);
        return false;
    }

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(uploadCmd, &beginInfo) != VK_SUCCESS)
    {
        vkFreeCommandBuffers(m_impl->device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
        m_impl->memory.DestroyBuffer(staging);
        return false;
    }

    const VkPipelineStageFlags2 shaderReadStages =
        VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT
        | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT
        | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;

    VulkanMemory::TransitionImageLayout(
        uploadCmd,
        entry->image.image,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        shaderReadStages,
        VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
        VK_PIPELINE_STAGE_2_COPY_BIT,
        VK_ACCESS_2_TRANSFER_WRITE_BIT);

    VkBufferImageCopy region{};
    region.bufferOffset = 0;
    region.bufferRowLength = 0;
    region.bufferImageHeight = 0;
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.mipLevel = 0;
    region.imageSubresource.baseArrayLayer = 0;
    region.imageSubresource.layerCount = 1;
    region.imageOffset =
    {
        static_cast<i32>(x),
        static_cast<i32>(y),
        0
    };
    region.imageExtent = { width, height, 1u };

    vkCmdCopyBufferToImage(
        uploadCmd,
        staging.buffer,
        entry->image.image,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        1,
        &region);

    VulkanMemory::TransitionImageLayout(
        uploadCmd,
        entry->image.image,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        VK_PIPELINE_STAGE_2_COPY_BIT,
        VK_ACCESS_2_TRANSFER_WRITE_BIT,
        shaderReadStages,
        VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

    if (vkEndCommandBuffer(uploadCmd) != VK_SUCCESS)
    {
        vkFreeCommandBuffers(m_impl->device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
        m_impl->memory.DestroyBuffer(staging);
        return false;
    }

    VkSubmitInfo submitInfo{};
    submitInfo.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers    = &uploadCmd;
    if (vkQueueSubmit(m_impl->device.GraphicsQueue(), 1, &submitInfo, VK_NULL_HANDLE) != VK_SUCCESS)
    {
        vkFreeCommandBuffers(m_impl->device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
        m_impl->memory.DestroyBuffer(staging);
        return false;
    }

    m_impl->WarnQueueWaitIdleDuringFrame("UpdateRuntimeTextureRegionR16Snorm");
    vkQueueWaitIdle(m_impl->device.GraphicsQueue());
    m_impl->memory.FlushDeferredBufferDestroys();
    vkFreeCommandBuffers(m_impl->device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
    m_impl->memory.DestroyBuffer(staging);
    return true;
}

bool Renderer::UpdateRuntimeTextureR16Snorm(u32 textureIndex,
                                            Span<const i16> snormPixels,
                                            u32 width,
                                            u32 height)
{
    if (m_impl == nullptr
        || !m_impl->bindlessReady
        || textureIndex == kInvalidIndex
        || width == 0
        || height == 0)
    {
        return false;
    }

    const usize requiredElements = static_cast<usize>(width) * static_cast<usize>(height);
    if (snormPixels.Size() < requiredElements)
    {
        return false;
    }

    Impl::RuntimeTextureEntry* entry = nullptr;
    for (u32 i = 0; i < m_impl->runtimeTextureCount; ++i)
    {
        Impl::RuntimeTextureEntry& candidate = m_impl->runtimeTextures[i];
        if (candidate.valid && candidate.textureIndex == textureIndex)
        {
            entry = &candidate;
            break;
        }
    }

    if (entry == nullptr)
    {
        return false;
    }

    if (entry->image.format != VK_FORMAT_R16_SNORM)
    {
        return false;
    }

    if (entry->image.extent.width == width && entry->image.extent.height == height)
    {
        return UpdateRuntimeTextureRegionR16Snorm(textureIndex, snormPixels, 0u, 0u, width, height);
    }

    vkResetCommandPool(m_impl->device.Device(), m_impl->uploadCommandPool, 0);

    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool        = m_impl->uploadCommandPool;
    allocInfo.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = 1;

    VkCommandBuffer uploadCmd = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(m_impl->device.Device(), &allocInfo, &uploadCmd) != VK_SUCCESS)
    {
        return false;
    }

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(uploadCmd, &beginInfo) != VK_SUCCESS)
    {
        vkFreeCommandBuffers(m_impl->device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
        return false;
    }

    const VkDeviceSize requiredBytes = static_cast<VkDeviceSize>(requiredElements * sizeof(i16));
    VulkanImage image = m_impl->memory.CreateImageWithData(
        snormPixels.Data(),
        requiredBytes,
        { width, height, 1 },
        VK_FORMAT_R16_SNORM,
        0,
        uploadCmd);

    if (vkEndCommandBuffer(uploadCmd) != VK_SUCCESS)
    {
        vkFreeCommandBuffers(m_impl->device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
        if (image.image != VK_NULL_HANDLE)
        {
            m_impl->memory.DestroyImage(image);
        }
        return false;
    }

    VkSubmitInfo submitInfo{};
    submitInfo.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers    = &uploadCmd;
    if (vkQueueSubmit(m_impl->device.GraphicsQueue(), 1, &submitInfo, VK_NULL_HANDLE) != VK_SUCCESS)
    {
        vkFreeCommandBuffers(m_impl->device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
        if (image.image != VK_NULL_HANDLE)
        {
            m_impl->memory.DestroyImage(image);
        }
        return false;
    }

    m_impl->WarnQueueWaitIdleDuringFrame("UpdateRuntimeTextureR16Snorm");
    vkQueueWaitIdle(m_impl->device.GraphicsQueue());
    m_impl->memory.FlushDeferredBufferDestroys();
    vkFreeCommandBuffers(m_impl->device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);

    if (image.image == VK_NULL_HANDLE || image.view == VK_NULL_HANDLE)
    {
        if (image.image != VK_NULL_HANDLE)
        {
            m_impl->memory.DestroyImage(image);
        }
        return false;
    }

    m_impl->bindless.UpdateTexture(
        textureIndex,
        image.view,
        VK_NULL_HANDLE,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    if (entry->imguiDesc != VK_NULL_HANDLE)
    {
        if (m_impl->imguiInitialized)
        {
            ImGui_ImplVulkan_RemoveTexture(entry->imguiDesc);
        }
        entry->imguiDesc = VK_NULL_HANDLE;

        if (m_impl->imguiInitialized && m_impl->viewportSampler != VK_NULL_HANDLE)
        {
            entry->imguiDesc = ImGui_ImplVulkan_AddTexture(
                m_impl->viewportSampler,
                image.view,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            if (entry->imguiDesc == VK_NULL_HANDLE)
            {
                GEN_LOG_WARN(
                    Core::Log::Category::Renderer,
                    "[RuntimeTexture] Failed to refresh ImGui descriptor for texture index %u",
                    textureIndex);
            }
        }
    }

    if (entry->image.image != VK_NULL_HANDLE)
    {
        m_impl->memory.DestroyImage(entry->image);
    }

    entry->image = image;
    entry->textureIndex = textureIndex;
    entry->valid = true;
    return true;
}

bool Renderer::RegisterRuntimeTextureRgba8ImGui(Span<const u8> rgbaPixels,
                                                u32 width,
                                                u32 height,
                                                u32& outTextureIndex,
                                                void*& outImGuiTextureId,
                                                bool useSrgbFormat)
{
    outTextureIndex = 0;
    outImGuiTextureId = nullptr;

    if (m_impl == nullptr
        || !m_impl->imguiInitialized
        || m_impl->viewportSampler == VK_NULL_HANDLE)
    {
        return false;
    }

    if (!RegisterRuntimeTextureRgba8(rgbaPixels, width, height, outTextureIndex, useSrgbFormat))
    {
        return false;
    }

    Impl::RuntimeTextureEntry* entry = nullptr;
    for (u32 i = 0; i < m_impl->runtimeTextureCount; ++i)
    {
        Impl::RuntimeTextureEntry& candidate = m_impl->runtimeTextures[i];
        if (candidate.valid && candidate.textureIndex == outTextureIndex)
        {
            entry = &candidate;
            break;
        }
    }

    if (entry == nullptr || entry->image.view == VK_NULL_HANDLE)
    {
        return false;
    }

    entry->imguiDesc = ImGui_ImplVulkan_AddTexture(
        m_impl->viewportSampler,
        entry->image.view,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    if (entry->imguiDesc == VK_NULL_HANDLE)
    {
        return false;
    }

    outImGuiTextureId = static_cast<void*>(entry->imguiDesc);
    return true;
}

bool Renderer::TryGetRuntimeTextureImGuiId(u32 textureIndex,
                                           void*& outImGuiTextureId)
{
    outImGuiTextureId = nullptr;

    if (m_impl == nullptr
        || !m_impl->imguiInitialized
        || m_impl->viewportSampler == VK_NULL_HANDLE
        || textureIndex == kInvalidIndex)
    {
        return false;
    }

    for (u32 i = 0; i < m_impl->runtimeTextureCount; ++i)
    {
        Impl::RuntimeTextureEntry& candidate = m_impl->runtimeTextures[i];
        if (!candidate.valid || candidate.textureIndex != textureIndex)
        {
            continue;
        }

        if (candidate.image.view == VK_NULL_HANDLE)
        {
            return false;
        }

        if (candidate.imguiDesc == VK_NULL_HANDLE)
        {
            candidate.imguiDesc = ImGui_ImplVulkan_AddTexture(
                m_impl->viewportSampler,
                candidate.image.view,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

            if (candidate.imguiDesc == VK_NULL_HANDLE)
            {
                return false;
            }
        }

        outImGuiTextureId = static_cast<void*>(candidate.imguiDesc);
        return true;
    }

    return false;
}

// ── Shadow Mapping (Phase 15) ──────────────────────────────────────────────

bool Renderer::SetupShadowMapping()
{
    auto& impl = *m_impl;

    const VkExtent3D atlasExtent = { impl.kShadowAtlasSize, impl.kShadowAtlasSize, 1 };
    impl.shadowAtlas = impl.memory.CreateImage(
        atlasExtent,
        VK_FORMAT_D32_SFLOAT,
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);

    if (impl.shadowAtlas.image == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create shadow atlas image");
        return false;
    }

    impl.shadowAtlas.view = impl.memory.CreateImageView(
        impl.shadowAtlas.image, VK_FORMAT_D32_SFLOAT, VK_IMAGE_ASPECT_DEPTH_BIT);
    if (impl.shadowAtlas.view == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create shadow atlas image view");
        TeardownShadowMapping();
        return false;
    }

    VkSamplerCreateInfo samplerInfo{};
    samplerInfo.sType         = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    samplerInfo.magFilter     = VK_FILTER_NEAREST;
    samplerInfo.minFilter     = VK_FILTER_NEAREST;
    samplerInfo.mipmapMode    = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    samplerInfo.addressModeU  = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    samplerInfo.addressModeV  = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    samplerInfo.addressModeW  = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    samplerInfo.borderColor   = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
    samplerInfo.compareEnable = VK_FALSE;
    samplerInfo.maxLod        = 1.0f;

    if (vkCreateSampler(impl.device.Device(), &samplerInfo, nullptr,
                         &impl.shadowSampler) != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create shadow sampler");
        TeardownShadowMapping();
        return false;
    }

    impl.shadowVert = impl.shader.LoadShader("Shaders/Shadow.vert.spv", VK_SHADER_STAGE_VERTEX_BIT);
    impl.shadowSkinnedVert = impl.shader.LoadShader("Shaders/ShadowSkinned.vert.spv", VK_SHADER_STAGE_VERTEX_BIT);
    impl.shadowFrag = impl.shader.LoadShader("Shaders/Shadow.frag.spv", VK_SHADER_STAGE_FRAGMENT_BIT);

    if (impl.shadowVert.module == VK_NULL_HANDLE ||
        impl.shadowSkinnedVert.module == VK_NULL_HANDLE ||
        impl.shadowFrag.module == VK_NULL_HANDLE)
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer, "Shadow shaders not found — shadows disabled");
        TeardownShadowMapping();
        return false;
    }

    GraphicsPipelineDesc shadowDesc{};
    shadowDesc.vertexShader   = &impl.shadowVert;
    shadowDesc.fragmentShader = &impl.shadowFrag;
    shadowDesc.colorFormat    = VK_FORMAT_UNDEFINED;
    shadowDesc.depthFormat    = VK_FORMAT_D32_SFLOAT;
    shadowDesc.raster.cullMode   = CullMode::Front;
    shadowDesc.raster.depthBias  = true;
    shadowDesc.depthStencil.depthTestEnable  = true;
    shadowDesc.depthStencil.depthWriteEnable = true;
    shadowDesc.depthStencil.depthCompareOp   = CompareOp::LessOrEqual;
    shadowDesc.vertexBindingStride           = kBindlessVertexStride;
    shadowDesc.overridePipelineLayout = impl.bindless.PipelineLayout();

    impl.shadowPipeline = impl.pipeline.CreateGraphicsPipeline(shadowDesc);
    if (impl.shadowPipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create shadow pipeline");
        TeardownShadowMapping();
        return false;
    }

    GraphicsPipelineDesc shadowSkinnedDesc = shadowDesc;
    shadowSkinnedDesc.vertexShader = &impl.shadowSkinnedVert;
    shadowSkinnedDesc.vertexBindingStride = kSkinnedVertexStride;
    impl.shadowSkinnedPipeline = impl.pipeline.CreateGraphicsPipeline(shadowSkinnedDesc);
    if (impl.shadowSkinnedPipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create skinned shadow pipeline");
        TeardownShadowMapping();
        return false;
    }

    // Create grass shadow pipeline (instance buffer path).
    if (impl.grassShadowVert.module != VK_NULL_HANDLE)
    {
        static constexpr u32 kGrassInstanceStride = 64u; // sizeof(Mat4x4)
        GraphicsPipelineDesc grassShadowDesc = shadowDesc;
        grassShadowDesc.vertexShader               = &impl.grassShadowVert;
        grassShadowDesc.vertexBindingStride         = kBindlessVertexStride;
        grassShadowDesc.instanceVertexBindingStride = kGrassInstanceStride;
        grassShadowDesc.instanceVertexFirstLocation = 4u;
        impl.grassShadowPipeline = impl.pipeline.CreateGraphicsPipeline(grassShadowDesc);
        if (impl.grassShadowPipeline.pipeline == VK_NULL_HANDLE)
        {
            GEN_LOG_WARN(Core::Log::Category::Renderer, "Failed to create grass shadow pipeline — grass shadows will use old path");
        }
    }

    impl.shadowReady = true;
    impl.shadowAtlasLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    GEN_LOG_INFO(Core::Log::Category::Renderer,
        "Shadow mapping initialized (%ux%u atlas, %u cascades)",
        impl.kShadowAtlasSize, impl.kShadowAtlasSize, impl.kShadowCascadeCount);
    return true;
}

void Renderer::TeardownShadowMapping()
{
    auto& impl = *m_impl;

    for (u32 i = 0; i < impl.shadowStridePipelineCount; ++i)
    {
        auto& entry = impl.shadowStridePipelines[i];
        if (!entry.valid)
        {
            continue;
        }

        impl.pipeline.DestroyPipeline(entry.pipeline);
        entry = {};
    }
    impl.shadowStridePipelineCount = 0;

    for (u32 i = 0; i < impl.grassShadowStridePipelineCount; ++i)
    {
        auto& entry = impl.grassShadowStridePipelines[i];
        if (!entry.valid)
        {
            continue;
        }

        impl.pipeline.DestroyPipeline(entry.pipeline);
        entry = {};
    }
    impl.grassShadowStridePipelineCount = 0;

    if (impl.shadowPipeline.pipeline != VK_NULL_HANDLE)
    {
        impl.pipeline.DestroyPipeline(impl.shadowPipeline);
    }

    if (impl.shadowSkinnedPipeline.pipeline != VK_NULL_HANDLE)
    {
        impl.pipeline.DestroyPipeline(impl.shadowSkinnedPipeline);
    }

    if (impl.grassShadowPipeline.pipeline != VK_NULL_HANDLE)
    {
        impl.pipeline.DestroyPipeline(impl.grassShadowPipeline);
    }

    if (impl.shadowFrag.module != VK_NULL_HANDLE)
    {
        impl.shader.DestroyShader(impl.shadowFrag);
    }
    if (impl.shadowVert.module != VK_NULL_HANDLE)
    {
        impl.shader.DestroyShader(impl.shadowVert);
    }
    if (impl.shadowSkinnedVert.module != VK_NULL_HANDLE)
    {
        impl.shader.DestroyShader(impl.shadowSkinnedVert);
    }

    if (impl.shadowSampler != VK_NULL_HANDLE)
    {
        vkDestroySampler(impl.device.Device(), impl.shadowSampler, nullptr);
        impl.shadowSampler = VK_NULL_HANDLE;
    }

    impl.ReleaseBindlessTextureSlot(impl.shadowAtlasTexIndex);

    if (impl.shadowAtlas.image != VK_NULL_HANDLE)
    {
        impl.memory.DestroyImage(impl.shadowAtlas);
    }

    impl.shadowReady = false;
}

// ── Ray-Traced Shadows Setup/Teardown (Phase 15-RT) ─────────────────────────

void Renderer::SetupRTShadows()
{
    auto& impl = *m_impl;

    // Probe RT capabilities (determines quality scaling, NOT shadow technique)
    impl.rtCapability.Probe(impl.device);
    const auto& info = impl.rtCapability.Info();

    if (!impl.rtCapability.IsRTAvailable())
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "[RT Shadow] GPU lacks RT extensions — RT dispatch will be skipped. "
            "CSM debug fallback available via debug flag.");
        return;
    }

    GEN_LOG_INFO(Core::Log::Category::Renderer,
        "[RT Shadow] PerfTier: %s | HW RT: %s | VRAM: %llu MB",
        info.perfTier == RTPerformanceTier::HardwareRT ? "HardwareRT" : "SoftwareRT",
        info.hasHardwareRTCores ? "yes" : "no",
        info.deviceLocalMemoryMB);

    // Initialize acceleration structure manager
    if (!impl.accelStructure.Initialize(&impl.device, &impl.memory))
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "[RT Shadow] Failed to initialize acceleration structures");
        return;
    }

    // Determine shadow resolution from capability quality preset.
    // Clamp only to valid bounds; do not force half-resolution on capable GPUs.
    const f32 rtResolutionScale = std::clamp(impl.rtCapability.ShadowResolutionScale(), 0.25f, 1.0f);
    u32 shadowW = static_cast<u32>(m_width  * rtResolutionScale);
    u32 shadowH = static_cast<u32>(m_height * rtResolutionScale);
    shadowW = std::max(shadowW, 1u);
    shadowH = std::max(shadowH, 1u);

    // Initialize RT shadow compute pipeline
        if (!impl.rtShadows.Initialize(
            &impl.device, &impl.memory, &impl.shader, m_width, m_height,
            impl.bindless.Set0Layout(), impl.bindless.Set0()))
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "[RT Shadow] Failed to initialize RT shadow pipeline");
        impl.accelStructure.Shutdown();
        return;
    }

    // Configure RT shadows from currently active directional-light settings.
    const f32 rtMaxDistance = impl.shadowDistance;

    RTShadowConfig rtConfig{};
    rtConfig.resolutionScale = rtResolutionScale;
    rtConfig.checkerboard    = impl.rtCapability.IsCheckerboardEnabled();
    // RT uses dedicated scene-scale bias values (not CSM shadow-map biases).
    const f32 rtSceneScale = std::max(rtMaxDistance, 1.0f);
    rtConfig.shadowBias      = 2.0e-5f * rtSceneScale;
    rtConfig.normalBias      = 6.0e-5f * rtSceneScale;
    rtConfig.cullingFlags    = BuildRTShadowCullingFlags(impl.rtShadowFeatureToggles);
    rtConfig.shadowDistance   = rtMaxDistance;
    rtConfig.maxRayDistance   = rtMaxDistance;
    impl.rtShadows.SetConfig(rtConfig);

    // Initialize denoiser
    if (!impl.shadowDenoiser.Initialize(
            &impl.device, &impl.memory, &impl.shader, shadowW, shadowH))
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "[RT Shadow] Failed to initialize shadow denoiser");
        impl.rtShadows.Shutdown();
        impl.accelStructure.Shutdown();
        return;
    }

    ShadowDenoiserConfig denoiseConfig{};
    const bool enableRTDenoiser = impl.rtShadowFeatureToggles.enableTemporalAccumulation ||
        impl.rtShadowFeatureToggles.enableSpatialFilter;
    denoiseConfig.spatialPasses = impl.rtShadowFeatureToggles.enableSpatialFilter
        ? impl.rtCapability.SpatialDenoisePassCount()
        : 0u;
    denoiseConfig.temporalAlpha = impl.rtShadowFeatureToggles.enableTemporalAccumulation ? 0.10f : 1.0f;
    denoiseConfig.depthThreshold = 0.004f;
    denoiseConfig.spatialSigma = 0.90f;
    denoiseConfig.depthSigma = 0.10f;
    denoiseConfig.enabled = enableRTDenoiser;
    impl.shadowDenoiser.SetConfig(denoiseConfig);

    // Use nearest sampling for RT mask lookups. Bilinear filtering on a binary/
    // high-contrast shadow mask creates visible dark/light halos at geometry edges.
    if (impl.rtShadowSampler == VK_NULL_HANDLE)
    {
        VkSamplerCreateInfo rtSamplerInfo{};
        rtSamplerInfo.sType        = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        rtSamplerInfo.magFilter    = VK_FILTER_NEAREST;
        rtSamplerInfo.minFilter    = VK_FILTER_NEAREST;
        rtSamplerInfo.mipmapMode   = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        rtSamplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        rtSamplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        rtSamplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;

        if (vkCreateSampler(impl.device.Device(), &rtSamplerInfo, nullptr, &impl.rtShadowSampler) != VK_SUCCESS)
        {
            GEN_LOG_WARN(Core::Log::Category::Renderer,
                "[RT Shadow] Failed to create RT shadow linear sampler; falling back to shadow sampler");
            impl.rtShadowSampler = impl.shadowSampler;
        }
    }

    VkImageView rtShadowView = (impl.shadowDenoiser.IsReady() && enableRTDenoiser)
        ? impl.shadowDenoiser.DenoisedView()
        : impl.rtShadows.ShadowMaskView();

    if (!impl.RegisterOrUpdateBindlessTextureSlot(
            impl.rtShadowTexIndex,
            rtShadowView,
            impl.rtShadowSampler,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            "rtShadow"))
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "[RT Shadow] Failed to register RT shadow texture; disabling RT shadows");
        impl.shadowDenoiser.Shutdown();
        impl.rtShadows.Shutdown();
        impl.accelStructure.Shutdown();
        return;
    }

    impl.rtShadowValid = false;
    impl.rtShadowReady = true;

    GEN_LOG_INFO(Core::Log::Category::Renderer,
        "[RT Shadow] PRIMARY shadow system initialized — %s, %ux%u shadow mask, %u denoise passes",
        info.perfTier == RTPerformanceTier::HardwareRT ? "HardwareRT" : "SoftwareRT",
        shadowW, shadowH,
        denoiseConfig.spatialPasses);
}

void Renderer::TeardownRTShadows()
{
    if (m_impl == nullptr) { return; }

    auto& impl = *m_impl;

    impl.ReleaseBindlessTextureSlot(impl.rtShadowTexIndex);

    if (impl.rtShadowSampler != VK_NULL_HANDLE && impl.rtShadowSampler != impl.shadowSampler)
    {
        vkDestroySampler(impl.device.Device(), impl.rtShadowSampler, nullptr);
    }
    impl.rtShadowSampler = VK_NULL_HANDLE;

    impl.shadowDenoiser.Shutdown();
    impl.rtShadows.Shutdown();
    impl.accelStructure.Shutdown();
    impl.rtShadowReady = false;
    impl.rtShadowValid = false;
}

void Renderer::ComputeCascadeData()
{
    auto& impl = *m_impl;

    const f32 nearClip  = impl.cameraNearZ;
    const f32 farClip   = std::min(impl.cameraFarZ, impl.shadowDistance);
    const f32 lambda    = impl.cascadeSplitLambda;

    f32 splits[Impl::kShadowCascadeCount];
    for (u32 i = 0; i < Impl::kShadowCascadeCount; ++i)
    {
        f32 p = static_cast<f32>(i + 1) / static_cast<f32>(Impl::kShadowCascadeCount);
        f32 logSplit = nearClip * std::pow(farClip / nearClip, p);
        f32 uniformSplit = nearClip + (farClip - nearClip) * p;
        splits[i] = lambda * logSplit + (1.0f - lambda) * uniformSplit;
        impl.cascadeSplitDistances[i] = splits[i];
    }

    const Mat4x4 invVP = impl.viewProjection.Inverse();
    const Vec3 lightDir = impl.lightDirection.NormalizedSafe();

    // Full camera frustum corners in NDC (Vulkan: z in [0,1])
    Vec3 ndcCorners[8] =
    {
        Vec3(-1.0f,  1.0f, 0.0f),
        Vec3( 1.0f,  1.0f, 0.0f),
        Vec3( 1.0f, -1.0f, 0.0f),
        Vec3(-1.0f, -1.0f, 0.0f),
        Vec3(-1.0f,  1.0f, 1.0f),
        Vec3( 1.0f,  1.0f, 1.0f),
        Vec3( 1.0f, -1.0f, 1.0f),
        Vec3(-1.0f, -1.0f, 1.0f),
    };

    // Unproject to world space
    Vec3 worldCorners[8];
    for (u32 i = 0; i < 8; ++i)
    {
        glm::vec4 wc = invVP.Glm() * glm::vec4(ndcCorners[i].Glm(), 1.0f);
        worldCorners[i] = Vec3(wc.x / wc.w, wc.y / wc.w, wc.z / wc.w);
    }

    for (u32 cascade = 0; cascade < Impl::kShadowCascadeCount; ++cascade)
    {
        f32 tNear = (cascade == 0) ? 0.0f
            : (splits[cascade - 1] - nearClip) / (farClip - nearClip);
        f32 tFar  = (splits[cascade] - nearClip) / (farClip - nearClip);

        // Interpolate near/far corners along the frustum rays
        Vec3 cascadeCorners[8];
        for (u32 i = 0; i < 4; ++i)
        {
            Vec3 ray = worldCorners[i + 4] - worldCorners[i];
            cascadeCorners[i]     = worldCorners[i] + ray * tNear;
            cascadeCorners[i + 4] = worldCorners[i] + ray * tFar;
        }

        Vec3 center = Vec3::Zero();
        for (u32 i = 0; i < 8; ++i)
        {
            center = center + cascadeCorners[i];
        }
        center = center * (1.0f / 8.0f);

        f32 radius = 0.0f;
        for (u32 i = 0; i < 8; ++i)
        {
            f32 dist = cascadeCorners[i].Distance(center);
            radius = std::max(radius, dist);
        }
        radius = std::ceil(radius * 16.0f) / 16.0f;

        Vec3 maxExtents(radius);
        Vec3 minExtents = Vec3::Zero() - maxExtents;

        Mat4x4 lightView = Mat4x4::LookAt(
            center - lightDir * (-minExtents.z + 10.0f),
            center,
            Vec3::Up());
        Mat4x4 lightProj = Mat4x4::Ortho(
            minExtents.x, maxExtents.x,
            minExtents.y, maxExtents.y,
            0.0f, maxExtents.z - minExtents.z + 20.0f);

        impl.cascadeViewProj[cascade] = lightProj * lightView;
    }
}

void Renderer::RecordShadowPass()
{
    auto& impl = *m_impl;
    VkCommandBuffer cmd = impl.commands.PrimaryCommandBuffer(m_currentFrame);

    VkPipelineStageFlags2 srcStage  = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    VkAccessFlags2        srcAccess = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    if (impl.shadowAtlasLayout == VK_IMAGE_LAYOUT_UNDEFINED)
    {
        srcStage  = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT;
        srcAccess = VK_ACCESS_2_NONE;
    }

    VulkanMemory::TransitionImageLayout(
        cmd, impl.shadowAtlas.image,
        impl.shadowAtlasLayout,
        VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        srcStage, srcAccess,
        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT,
        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        VK_IMAGE_ASPECT_DEPTH_BIT);

    impl.RefreshOwnedBindlessTextureSlotsForCurrentLayouts();
    impl.bindless.Bind(cmd, m_currentFrame);

    vkCmdSetDepthBias(cmd, 1.75f, 0.0f, 1.75f);

    VkPipeline currentShadowPipeline = VK_NULL_HANDLE;

    for (u32 cascade = 0; cascade < Impl::kShadowCascadeCount; ++cascade)
    {
        u32 offsetX = (cascade % 2) * Impl::kShadowCascadeRes;
        u32 offsetY = (cascade / 2) * Impl::kShadowCascadeRes;

        VkRenderingAttachmentInfo depthAttachment{};
        depthAttachment.sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        depthAttachment.imageView   = impl.shadowAtlas.view;
        depthAttachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depthAttachment.loadOp      = (cascade == 0) ? VK_ATTACHMENT_LOAD_OP_CLEAR
                                                     : VK_ATTACHMENT_LOAD_OP_LOAD;
        depthAttachment.storeOp     = VK_ATTACHMENT_STORE_OP_STORE;
        depthAttachment.clearValue.depthStencil = {1.0f, 0};

        VkRenderingInfo renderInfo{};
        renderInfo.sType                = VK_STRUCTURE_TYPE_RENDERING_INFO;
        renderInfo.renderArea.offset    = {
            static_cast<i32>(offsetX), static_cast<i32>(offsetY) };
        renderInfo.renderArea.extent    = {
            Impl::kShadowCascadeRes, Impl::kShadowCascadeRes };
        renderInfo.layerCount           = 1;
        renderInfo.pDepthAttachment     = &depthAttachment;

        vkCmdBeginRendering(cmd, &renderInfo);

        VkViewport viewport{};
        viewport.x        = static_cast<f32>(offsetX);
        viewport.y        = static_cast<f32>(offsetY);
        viewport.width    = static_cast<f32>(Impl::kShadowCascadeRes);
        viewport.height   = static_cast<f32>(Impl::kShadowCascadeRes);
        viewport.minDepth = 0.0f;
        viewport.maxDepth = 1.0f;
        vkCmdSetViewport(cmd, 0, 1, &viewport);

        VkRect2D scissor{};
        scissor.offset = {
            static_cast<i32>(offsetX), static_cast<i32>(offsetY) };
        scissor.extent = { Impl::kShadowCascadeRes, Impl::kShadowCascadeRes };
        vkCmdSetScissor(cmd, 0, 1, &scissor);

        for (u32 drawIndex = 0; drawIndex < impl.sceneDrawCount; ++drawIndex)
        {
            const auto& draw = impl.sceneDrawQueue[drawIndex];
            if (!draw.castShadows)
            {
                continue;
            }
            const auto& mesh = impl.sceneMeshCache[draw.meshCacheIndex];
            if (!mesh.valid) { continue; }

            const bool useSkinnedPipeline = draw.enableSkinning && mesh.vertexStride >= kSkinnedVertexStride;
            const CachedPipeline* selectedPipeline = useSkinnedPipeline ? &impl.shadowSkinnedPipeline : &impl.shadowPipeline;
            if (!useSkinnedPipeline && mesh.vertexStride != kBindlessVertexStride)
            {
                for (u32 i = 0; i < impl.shadowStridePipelineCount; ++i)
                {
                    const auto& variant = impl.shadowStridePipelines[i];
                    if (variant.valid && variant.vertexStride == mesh.vertexStride)
                    {
                        selectedPipeline = &variant.pipeline;
                        break;
                    }
                }
            }

            if (selectedPipeline->pipeline != currentShadowPipeline)
            {
                vkCmdBindPipeline(
                    cmd,
                    VK_PIPELINE_BIND_POINT_GRAPHICS,
                    selectedPipeline->pipeline);
                currentShadowPipeline = selectedPipeline->pipeline;
            }

            BindlessPushConstants pc{ drawIndex, cascade };
            vkCmdPushConstants(
                cmd, impl.bindless.PipelineLayout(),
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                0, sizeof(BindlessPushConstants), &pc);

            VkBuffer vertBuffer = mesh.vertexBuffer.buffer;
            VkDeviceSize vertOffset = 0;
            vkCmdBindVertexBuffers(cmd, 0, 1, &vertBuffer, &vertOffset);
            vkCmdBindIndexBuffer(cmd, mesh.indexBuffer.buffer,
                0, VK_INDEX_TYPE_UINT32);
            if (draw.isFoliage)
            {
                GPU_SCOPED_TIMER(cmd, "Foliage shadow pass");
                if (draw.grassRenderEnabled)
                {
                    GPU_SCOPED_TIMER(cmd, "Grass shadow pass");
                    vkCmdDrawIndexed(cmd, mesh.indexCount, 1, 0, 0, 0);
                }
                else
                {
                    GPU_SCOPED_TIMER(cmd, "Tree shadow pass");
                    vkCmdDrawIndexed(cmd, mesh.indexCount, 1, 0, 0, 0);
                }
            }
            else if (draw.useTerrainPipeline)
            {
                GPU_SCOPED_TIMER(cmd, "Terrain shadow pass");
                vkCmdDrawIndexed(cmd, mesh.indexCount, 1, 0, 0, 0);
            }
            else
            {
                vkCmdDrawIndexed(cmd, mesh.indexCount, 1, 0, 0, 0);
            }
        }

        VkDescriptorSet lastGrassMaterialDescriptor = VK_NULL_HANDLE;
        VkDescriptorSet lastGrassBindlessDescriptor = VK_NULL_HANDLE;
        VkBuffer lastGrassVertexBuffer = VK_NULL_HANDLE;
        VkBuffer lastGrassIndexBuffer = VK_NULL_HANDLE;
        VkBuffer lastGrassInstanceBuffer = VK_NULL_HANDLE;

        auto recordProceduralGrassCompute = [&](Impl::GrassRenderBatch& batch)
        {
            if (!batch.gpuProcedural || batch.gpuGenerationRecordedThisFrame)
            {
                return;
            }

            if (impl.proceduralGrassComputePipeline == VK_NULL_HANDLE
                || impl.proceduralGrassComputePipelineLayout == VK_NULL_HANDLE
                || batch.gpuComputeSet == VK_NULL_HANDLE
                || batch.gpuTileDispatchBuffer.buffer == VK_NULL_HANDLE
                || batch.gpuTypeBuffer.buffer == VK_NULL_HANDLE
                || batch.gpuCounterBuffer.buffer == VK_NULL_HANDLE
                || batch.gpuIndirectBuffer.buffer == VK_NULL_HANDLE
                || batch.instanceBuffer.buffer == VK_NULL_HANDLE)
            {
                return;
            }

            if (batch.gpuCounterBuffer.mappedData != nullptr)
            {
                const u32 drawCount = static_cast<u32>(batch.gpuPayload.dispatchChunks.size());
                const size_t counterBytes =
                    sizeof(ProceduralGrassComputeCounterGPU)
                    + sizeof(ProceduralGrassComputeChunkCounterGPU) * static_cast<size_t>(std::max(drawCount, 1u));
                std::memset(batch.gpuCounterBuffer.mappedData, 0, counterBytes);
                auto* counterReset = static_cast<ProceduralGrassComputeCounterGPU*>(batch.gpuCounterBuffer.mappedData);
                counterReset->chunkCount = drawCount;
            }
            if (batch.gpuIndirectBuffer.mappedData != nullptr)
            {
                auto* commandReset = static_cast<VkDrawIndexedIndirectCommand*>(batch.gpuIndirectBuffer.mappedData);
                const u32 drawCount = static_cast<u32>(batch.gpuPayload.dispatchChunks.size());
                for (u32 drawIndex = 0u; drawIndex < std::max(drawCount, 1u); ++drawIndex)
                {
                    VkDrawIndexedIndirectCommand cmdReset{};
                    cmdReset.indexCount = batch.indexCount;
                    cmdReset.instanceCount = 0u;
                    cmdReset.firstIndex = batch.firstIndex;
                    cmdReset.vertexOffset = batch.vertexOffset;
                    cmdReset.firstInstance = (drawIndex < drawCount)
                        ? batch.gpuPayload.dispatchChunks[drawIndex].chunkInstanceBaseOffset
                        : 0u;
                    commandReset[drawIndex] = cmdReset;
                }
            }

            VkBufferMemoryBarrier2 preBarriers[4]{};
            auto fillPreBarrier = [](VkBufferMemoryBarrier2& barrier, VkBuffer buffer)
            {
                barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
                barrier.srcStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
                barrier.srcAccessMask = VK_ACCESS_2_HOST_WRITE_BIT;
                barrier.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
                barrier.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
                barrier.buffer = buffer;
                barrier.offset = 0;
                barrier.size = VK_WHOLE_SIZE;
            };
            fillPreBarrier(preBarriers[0], batch.gpuTileDispatchBuffer.buffer);
            fillPreBarrier(preBarriers[1], batch.gpuTypeBuffer.buffer);
            fillPreBarrier(preBarriers[2], batch.gpuCounterBuffer.buffer);
            fillPreBarrier(preBarriers[3], batch.gpuIndirectBuffer.buffer);

            VkDependencyInfo preDep{};
            preDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            preDep.bufferMemoryBarrierCount = 4u;
            preDep.pBufferMemoryBarriers = preBarriers;
            vkCmdPipelineBarrier2(cmd, &preDep);

            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, impl.proceduralGrassComputePipeline);
            vkCmdBindDescriptorSets(
                cmd,
                VK_PIPELINE_BIND_POINT_COMPUTE,
                impl.proceduralGrassComputePipelineLayout,
                0,
                1,
                &batch.gpuComputeSet,
                0,
                nullptr);

            ProceduralGrassComputePushConstants pc{};
            std::memcpy(pc.terrainWorld, batch.gpuPayload.terrainWorld.Data(), sizeof(pc.terrainWorld));
            pc.terrainWidth = batch.gpuPayload.terrainWidth;
            pc.terrainLength = batch.gpuPayload.terrainLength;
            pc.terrainMaxHeight = batch.gpuPayload.terrainMaxHeight;
            pc.chunkCount = static_cast<u32>(batch.gpuPayload.dispatchChunks.size());
            pc.maxGeneratedInstances = std::max(batch.gpuPayload.maxGeneratedInstances, 1u);
            pc.terrainHeightTextureIndex = batch.gpuPayload.terrainHeightTextureIndex;
            pc.terrainWeightTextureIndex = batch.gpuPayload.terrainWeightTextureIndex;
            pc.cameraLocalX = batch.gpuPayload.cameraLocalX;
            pc.cameraLocalZ = batch.gpuPayload.cameraLocalZ;
            pc.fadeDistance = std::max(batch.gpuPayload.fadeDistance, 0.0f);
            pc.lodStartDistance = std::max(batch.gpuPayload.lodStartDistance, 0.0f);
            pc.lodEndDistance = std::max(batch.gpuPayload.lodEndDistance, pc.lodStartDistance);

            vkCmdPushConstants(
                cmd,
                impl.proceduralGrassComputePipelineLayout,
                VK_SHADER_STAGE_COMPUTE_BIT,
                0,
                sizeof(pc),
                &pc);

            u32 maxCandidateCount = 1u;
            for (const ProceduralGrassChunkDispatchGPU& dispatchChunk : batch.gpuPayload.dispatchChunks)
            {
                const u32 cellsPerChunk = std::max(dispatchChunk.cellsPerChunk, 1u);
                const u32 candidatesPerAxis = std::max(dispatchChunk.candidatesPerAxis, 1u);
                const u32 candidateCount = cellsPerChunk * cellsPerChunk * candidatesPerAxis * candidatesPerAxis;
                maxCandidateCount = std::max(maxCandidateCount, candidateCount);
            }
            const u32 groupX = (std::max(pc.chunkCount, 1u) + 7u) / 8u;
            const u32 groupY = (maxCandidateCount + 7u) / 8u;
            vkCmdDispatch(cmd, groupX, groupY, 1u);

            VkBufferMemoryBarrier2 postBarriers[3]{};
            auto fillPostBarrier = [](VkBufferMemoryBarrier2& barrier, VkBuffer buffer)
            {
                barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
                barrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
                barrier.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
                barrier.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT;
                barrier.dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT;
                barrier.buffer = buffer;
                barrier.offset = 0;
                barrier.size = VK_WHOLE_SIZE;
            };
            fillPostBarrier(postBarriers[0], batch.instanceBuffer.buffer);
            fillPostBarrier(postBarriers[1], batch.gpuCounterBuffer.buffer);
            fillPostBarrier(postBarriers[2], batch.gpuIndirectBuffer.buffer);

            VkDependencyInfo postDep{};
            postDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            postDep.bufferMemoryBarrierCount = 3u;
            postDep.pBufferMemoryBarriers = postBarriers;
            vkCmdPipelineBarrier2(cmd, &postDep);

            batch.gpuGenerationRecordedThisFrame = true;
        };

        for (Impl::GrassRenderBatch* batch : impl.submittedGrassBatchList)
        {
            if (batch == nullptr)
            {
                continue;
            }

            if (!batch->castShadows || !HasLiveGrassSubmissionPayload(*batch))
            {
                continue;
            }

            if (batch->gpuProcedural && !HasProceduralGrassDrawResources(*batch))
            {
                continue;
            }

            const auto& resolved = batch->resolvedState;
            if (resolved.shadowPipeline == VK_NULL_HANDLE
                || resolved.pipelineLayout == VK_NULL_HANDLE
                || resolved.vertexBuffer == VK_NULL_HANDLE
                || resolved.indexBuffer == VK_NULL_HANDLE)
            {
                continue;
            }

            if (resolved.shadowPipeline != currentShadowPipeline)
            {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, resolved.shadowPipeline);
                currentShadowPipeline = resolved.shadowPipeline;
            }

            if (resolved.materialDescriptorSet != lastGrassMaterialDescriptor
                || resolved.bindlessDescriptorSet != lastGrassBindlessDescriptor)
            {
                VkDescriptorSet sets[2] = { resolved.materialDescriptorSet, resolved.bindlessDescriptorSet };
                vkCmdBindDescriptorSets(
                    cmd,
                    VK_PIPELINE_BIND_POINT_GRAPHICS,
                    resolved.pipelineLayout,
                    0,
                    2,
                    sets,
                    0,
                    nullptr);
                lastGrassMaterialDescriptor = resolved.materialDescriptorSet;
                lastGrassBindlessDescriptor = resolved.bindlessDescriptorSet;
            }

            const BindlessPushConstants pc{ batch->firstDrawIndex, cascade };
            vkCmdPushConstants(
                cmd,
                resolved.pipelineLayout,
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                0,
                sizeof(BindlessPushConstants),
                &pc);

            if (resolved.vertexBuffer != lastGrassVertexBuffer)
            {
                vkCmdBindVertexBuffers(cmd, 0, 1, &resolved.vertexBuffer, &resolved.vertexOffset);
                lastGrassVertexBuffer = resolved.vertexBuffer;
            }
            if (resolved.indexBuffer != lastGrassIndexBuffer)
            {
                vkCmdBindIndexBuffer(cmd, resolved.indexBuffer, 0, VK_INDEX_TYPE_UINT32);
                lastGrassIndexBuffer = resolved.indexBuffer;
            }
            if (resolved.instanceBuffer != VK_NULL_HANDLE && resolved.instanceBuffer != lastGrassInstanceBuffer)
            {
                vkCmdBindVertexBuffers(cmd, 1, 1, &resolved.instanceBuffer, &resolved.instanceOffset);
                lastGrassInstanceBuffer = resolved.instanceBuffer;
            }

            recordProceduralGrassCompute(*batch);

            impl.RecordSceneDrawCommand(batch->gpuProcedural ? std::max(batch->gpuIndirectDrawCount, 1u) : batch->instanceCount);
            GPU_SCOPED_TIMER(cmd, "Grass shadow pass");
            if (batch->gpuProcedural)
            {
                vkCmdDrawIndexedIndirect(
                    cmd,
                    batch->gpuIndirectBuffer.buffer,
                    0,
                    std::max(batch->gpuIndirectDrawCount, 1u),
                    sizeof(VkDrawIndexedIndirectCommand));
            }
            else
            {
                vkCmdDrawIndexed(
                    cmd,
                    resolved.indexCount,
                    resolved.instanceCount,
                    resolved.firstIndex,
                    resolved.vertexOffsetIndex,
                    0);
            }
        }

        vkCmdEndRendering(cmd);
    }

    VulkanMemory::TransitionImageLayout(
        cmd, impl.shadowAtlas.image,
        VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
        VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
        VK_IMAGE_ASPECT_DEPTH_BIT);

    impl.shadowAtlasLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
}

void Renderer::SetViewProjection(const Mat4x4& viewProj)
{
    GEN_ASSERT(m_isInitialized, "Renderer not initialized");
    m_impl->viewProjection = viewProj;
}

void Renderer::SetCameraData(const Mat4x4& view, const Mat4x4& proj,
                             f32 nearZ, f32 farZ, const Vec3& position)
{
    GEN_ASSERT(m_isInitialized, "Renderer not initialized");
    constexpr f32 kMinNearPlane = 0.01f;
    constexpr f32 kMinFarRange = 1.0f;
    constexpr f32 kFarPlaneFloor = 10000.0f;
    const f32 sanitizedNear = std::max(nearZ, kMinNearPlane);
    const f32 sanitizedFar = std::max(std::max(farZ, kFarPlaneFloor), sanitizedNear + kMinFarRange);

    m_impl->viewMatrix     = view;
    m_impl->projMatrix     = proj;
    m_impl->cameraNearZ    = sanitizedNear;
    m_impl->cameraFarZ     = sanitizedFar;
    m_impl->cameraPosition = position;
}

void Renderer::SetDirectionalLight(const Vec3& direction, const Vec3& color,
                                   f32 intensity, bool castShadows,
                                   f32 shadowBias, f32 normalBias,
                                   f32 cascadeLambda, f32 shadowDistance,
                                   f32 rtShadowMaxDistanceOverride,
                                   bool dynamicShadowDistanceScaling)
{
    GEN_ASSERT(m_isInitialized, "Renderer not initialized");
    const f32 capabilityShadowMax = m_impl->rtCapability.Info().maxShadowDistance;
    const f32 effectiveShadowMax =
        (rtShadowMaxDistanceOverride > 0.0f)
            ? rtShadowMaxDistanceOverride
            : capabilityShadowMax;
    const f32 clampedShadowDistance =
        (effectiveShadowMax > 0.0f)
            ? std::min(shadowDistance, effectiveShadowMax)
            : shadowDistance;

    m_impl->lightDirection     = direction;
    m_impl->lightColor         = color;
    m_impl->lightIntensity     = intensity;
    m_impl->lightCastShadows   = castShadows;
    m_impl->shadowBias         = shadowBias;
    m_impl->shadowNormalBias   = normalBias;
    m_impl->cascadeSplitLambda = cascadeLambda;
    m_impl->shadowDistance     = clampedShadowDistance;
    m_impl->dynamicShadowDistanceScaling = dynamicShadowDistanceScaling;

    if (m_impl->rtShadowReady)
    {
        RTShadowConfig rtConfig{};
        rtConfig.resolutionScale = std::clamp(m_impl->rtCapability.ShadowResolutionScale(), 0.25f, 1.0f);
        rtConfig.checkerboard    = m_impl->rtCapability.IsCheckerboardEnabled();
        const f32 rtSceneScale = std::max(m_impl->shadowDistance, 1.0f);
        rtConfig.shadowBias      = 2.0e-5f * rtSceneScale;
        rtConfig.normalBias      = 6.0e-5f * rtSceneScale;
        rtConfig.cullingFlags    = BuildRTShadowCullingFlags(m_impl->rtShadowFeatureToggles);
        rtConfig.shadowDistance  = m_impl->shadowDistance;
        rtConfig.maxRayDistance  = m_impl->shadowDistance;
        m_impl->rtShadows.SetConfig(rtConfig);
    }
}

// ── Shadow Mode (Phase 15-RT) ─────────────────────────────────────────────

void Renderer::SetShadowMode(ShadowMode mode)
{
    GEN_ASSERT(m_isInitialized, "Renderer not initialized");
    m_impl->csmDebugEnabled = (mode == ShadowMode::CSMDebug);
    m_impl->rtCapability.SetShadowMode(
        m_impl->csmDebugEnabled
            ? ShadowMode::CSMDebug
            : ShadowMode::RayTraced);
}

ShadowMode Renderer::GetShadowMode() const
{
    return m_impl->csmDebugEnabled ? ShadowMode::CSMDebug : ShadowMode::RayTraced;
}

bool Renderer::IsRTShadowActive() const
{
    return !m_impl->csmDebugEnabled;
}

void Renderer::SetRTShadowFeatureToggles(const RTShadowFeatureToggles& toggles)
{
    GEN_ASSERT(m_isInitialized, "Renderer not initialized");

    m_impl->rtShadowFeatureToggles = toggles;

    if (m_impl->rtShadowReady)
    {
        RTShadowConfig config = m_impl->rtShadows.Config();
        config.cullingFlags = BuildRTShadowCullingFlags(toggles);
        m_impl->rtShadows.SetConfig(config);
    }

    if (m_impl->rtShadowReady && m_impl->shadowDenoiser.IsReady())
    {
        ShadowDenoiserConfig config{};
        const bool enableRTDenoiser = toggles.enableSpatialFilter || toggles.enableTemporalAccumulation;
        config.spatialPasses = toggles.enableSpatialFilter
            ? m_impl->rtCapability.SpatialDenoisePassCount()
            : 0u;
        config.temporalAlpha = toggles.enableTemporalAccumulation ? 0.10f : 1.0f;
        config.depthThreshold = 0.004f;
        config.spatialSigma = 0.90f;
        config.depthSigma = 0.10f;
        config.enabled = enableRTDenoiser;
        m_impl->shadowDenoiser.SetConfig(config);

        VkImageView rtShadowView = enableRTDenoiser
            ? m_impl->shadowDenoiser.DenoisedView()
            : m_impl->rtShadows.ShadowMaskView();

        if (!m_impl->ReplaceBindlessTextureSlotLive(
                m_currentFrame,
                m_impl->rtShadowTexIndex,
                rtShadowView,
                m_impl->rtShadowSampler,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                "rtShadow"))
        {
            GEN_LOG_WARN(Core::Log::Category::Renderer,
                "[RT Shadow] Failed to update RT shadow texture source after feature toggle change; keeping previous texture binding");
        }
    }
}

RTShadowFeatureToggles Renderer::GetRTShadowFeatureToggles() const
{
    return m_impl->rtShadowFeatureToggles;
}

void Renderer::DrawBindlessQuad()
{
    GEN_ASSERT(m_isInitialized, "Renderer not initialized");

    if (!m_impl->bindlessReady) { return; }

    // Phase 11.5d: Update the transform SSBO with viewProj * model.
    // The demo uses a single identity model matrix at slot 0.
    // Pre-multiplying viewProj * identity = viewProj gives us the combined MVP.
    GpuTransform mvpTransform{};
    const f32* vpData = m_impl->viewProjection.Data();
    for (u32 i = 0; i < 16; ++i)
    {
        mvpTransform.mvp[i] = vpData[i];
    }
    const Mat4x4 identity = Mat4x4::Identity();
    const f32* idData = identity.Data();
    for (u32 i = 0; i < 16; ++i)
    {
        mvpTransform.model[i] = idData[i];
    }
    m_impl->bindless.UpdateTransforms(m_currentFrame, &mvpTransform, 1);

    // Phase 9: Register a frame graph pass that draws the bindless textured quad.
    const FGTextureId depthTex = m_impl->frameGraph.CreateTexture(
        FGTextureDesc{
            .width = 0,
            .height = 0,
            .format = Format::D32_Sfloat,
            .debugName = "BindlessQuadDepth"
        });

    m_impl->frameGraph.AddPass("BindlessQuadPass",
        [this, depthTex](PassResources& res) -> FrameGraphBuilder::ExecuteFn
        {
            res.WriteColor(0, res.GetBackbuffer());
            res.WriteDepth(depthTex);
            return [this](CommandList& cmd)
            {
                VkCommandBuffer vkCmd = static_cast<VkCommandBuffer>(
                    cmd.GetNativeCommandBuffer());

                // Bind the bindless pipeline
                vkCmdBindPipeline(vkCmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                    m_impl->bindlessPipeline.pipeline);

                // Bind global bindless descriptor sets (textures + SSBOs)
                m_impl->RefreshOwnedBindlessTextureSlotsForCurrentLayouts();
            m_impl->bindless.Bind(vkCmd, m_currentFrame);

                // Push per-draw constants: transformIndex=0, materialIndex=0
                BindlessPushConstants pc{0, 0};
                vkCmdPushConstants(
                    vkCmd,
                    m_impl->bindless.PipelineLayout(),
                    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                    0,
                    sizeof(BindlessPushConstants),
                    &pc);

                // Bind quad vertex + index buffers
                VkBuffer     vertBufs[] = { m_impl->quadVertexBuffer.buffer };
                VkDeviceSize offsets[]  = { 0 };
                vkCmdBindVertexBuffers(vkCmd, 0, 1, vertBufs, offsets);
                vkCmdBindIndexBuffer(vkCmd, m_impl->quadIndexBuffer.buffer,
                    0, VK_INDEX_TYPE_UINT32);

                // 6 indices = 2 triangles = 1 quad
                vkCmdDrawIndexed(vkCmd, 6, 1, 0, 0, 0);
            };
        });
}

bool Renderer::EnsureBindlessStridePipeline(u32 vertexStride)
{
    if (!m_impl->bindlessReady)
    {
        return false;
    }

    if (vertexStride == 0 || vertexStride == kBindlessVertexStride)
    {
        return true;
    }

    for (u32 i = 0; i < m_impl->bindlessStridePipelineCount; ++i)
    {
        const auto& entry = m_impl->bindlessStridePipelines[i];
        if (entry.valid && entry.vertexStride == vertexStride)
        {
            return true;
        }
    }

    if (m_impl->bindlessStridePipelineCount >= kMaxStridePipelineVariants)
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "Bindless stride pipeline cache full (%u variants)",
            kMaxStridePipelineVariants);
        return false;
    }

    GraphicsPipelineDesc pipeDesc{};
    pipeDesc.vertexShader          = &m_impl->bindlessVert;
    pipeDesc.fragmentShader        = &m_impl->bindlessFrag;
    pipeDesc.topology              = PrimitiveTopology::TriangleList;
    pipeDesc.raster.cullMode       = CullMode::None;
    pipeDesc.raster.frontFace      = FrontFace::CounterClockwise;
    pipeDesc.depthStencil.depthTestEnable  = true;
    pipeDesc.depthStencil.depthWriteEnable = true;
    pipeDesc.depthStencil.depthCompareOp = CompareOp::GreaterOrEqual;
    pipeDesc.blend.blendEnable     = false;
    pipeDesc.colorFormat           = kSceneHdrFormat;
    pipeDesc.depthFormat           = VK_FORMAT_D32_SFLOAT;
    pipeDesc.vertexBindingStride   = vertexStride;
    pipeDesc.overridePipelineLayout = m_impl->bindless.PipelineLayout();

    CachedPipeline pipeline = m_impl->pipeline.CreateGraphicsPipeline(pipeDesc);
    if (pipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "Failed to create bindless pipeline variant for stride %u",
            vertexStride);
        return false;
    }

    auto& slot = m_impl->bindlessStridePipelines[m_impl->bindlessStridePipelineCount++];
    slot.vertexStride = vertexStride;
    slot.pipeline     = pipeline;
    slot.valid        = true;
    return true;
}

bool Renderer::EnsureTerrainStridePipeline(u32 vertexStride)
{
    if (!m_impl->bindlessReady)
    {
        return false;
    }

    if (vertexStride == 0 || vertexStride == kBindlessVertexStride)
    {
        return true;
    }

    for (u32 i = 0; i < m_impl->terrainStridePipelineCount; ++i)
    {
        const auto& entry = m_impl->terrainStridePipelines[i];
        if (entry.valid && entry.vertexStride == vertexStride)
        {
            return true;
        }
    }

    if (m_impl->terrainStridePipelineCount >= kMaxStridePipelineVariants)
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "Terrain stride pipeline cache full (%u variants)",
            kMaxStridePipelineVariants);
        return false;
    }

    GraphicsPipelineDesc pipeDesc{};
    pipeDesc.vertexShader          = &m_impl->terrainVert;
    pipeDesc.fragmentShader        = &m_impl->terrainFrag;
    pipeDesc.topology              = PrimitiveTopology::TriangleList;
    pipeDesc.raster.cullMode       = CullMode::None;
    pipeDesc.raster.frontFace      = FrontFace::CounterClockwise;
    pipeDesc.depthStencil.depthTestEnable  = true;
    pipeDesc.depthStencil.depthWriteEnable = true;
    pipeDesc.depthStencil.depthCompareOp = CompareOp::GreaterOrEqual;
    pipeDesc.blend.blendEnable     = false;
    pipeDesc.colorFormat           = kSceneHdrFormat;
    pipeDesc.depthFormat           = VK_FORMAT_D32_SFLOAT;
    pipeDesc.vertexBindingStride   = vertexStride;
    pipeDesc.overridePipelineLayout = m_impl->bindless.PipelineLayout();

    CachedPipeline pipeline = m_impl->pipeline.CreateGraphicsPipeline(pipeDesc);
    if (pipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "Failed to create terrain pipeline variant for stride %u",
            vertexStride);
        return false;
    }

    auto& slot = m_impl->terrainStridePipelines[m_impl->terrainStridePipelineCount++];
    slot.vertexStride = vertexStride;
    slot.pipeline = pipeline;
    slot.valid = true;
    return true;
}

bool Renderer::EnsureBindlessTransparentStridePipeline(u32 vertexStride)
{
    if (!m_impl->bindlessReady)
    {
        return false;
    }

    if (vertexStride == 0 || vertexStride == kBindlessVertexStride)
    {
        return true;
    }

    for (u32 i = 0; i < m_impl->bindlessTransparentStridePipelineCount; ++i)
    {
        const auto& entry = m_impl->bindlessTransparentStridePipelines[i];
        if (entry.valid && entry.vertexStride == vertexStride)
        {
            return true;
        }
    }

    if (m_impl->bindlessTransparentStridePipelineCount >= kMaxStridePipelineVariants)
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "Transparent bindless stride pipeline cache full (%u variants)",
            kMaxStridePipelineVariants);
        return false;
    }

    GraphicsPipelineDesc pipeDesc{};
    pipeDesc.vertexShader          = &m_impl->bindlessVert;
    pipeDesc.fragmentShader        = &m_impl->bindlessFrag;
    pipeDesc.topology              = PrimitiveTopology::TriangleList;
    pipeDesc.raster.cullMode       = CullMode::None;
    pipeDesc.raster.frontFace      = FrontFace::CounterClockwise;
    pipeDesc.depthStencil.depthTestEnable  = true;
    pipeDesc.depthStencil.depthWriteEnable = false;
    pipeDesc.depthStencil.depthCompareOp = CompareOp::GreaterOrEqual;
    pipeDesc.blend.blendEnable     = true;
    pipeDesc.blend.srcColorFactor = BlendFactor::SrcAlpha;
    pipeDesc.blend.dstColorFactor = BlendFactor::OneMinusSrcAlpha;
    pipeDesc.blend.colorBlendOp = BlendOp::Add;
    pipeDesc.blend.srcAlphaFactor = BlendFactor::One;
    pipeDesc.blend.dstAlphaFactor = BlendFactor::OneMinusSrcAlpha;
    pipeDesc.blend.alphaBlendOp = BlendOp::Add;
    pipeDesc.colorFormat           = kSceneHdrFormat;
    pipeDesc.depthFormat           = VK_FORMAT_D32_SFLOAT;
    pipeDesc.vertexBindingStride   = vertexStride;
    pipeDesc.overridePipelineLayout = m_impl->bindless.PipelineLayout();

    CachedPipeline pipeline = m_impl->pipeline.CreateGraphicsPipeline(pipeDesc);
    if (pipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "Failed to create transparent bindless pipeline variant for stride %u",
            vertexStride);
        return false;
    }

    auto& slot = m_impl->bindlessTransparentStridePipelines[m_impl->bindlessTransparentStridePipelineCount++];
    slot.vertexStride = vertexStride;
    slot.pipeline     = pipeline;
    slot.valid        = true;
    return true;
}

bool Renderer::EnsureBindlessRefractionStridePipeline(u32 vertexStride)
{
    if (!m_impl->bindlessReady)
    {
        return false;
    }

    if (vertexStride == 0 || vertexStride == kBindlessVertexStride)
    {
        return true;
    }

    for (u32 i = 0; i < m_impl->bindlessRefractionStridePipelineCount; ++i)
    {
        const auto& entry = m_impl->bindlessRefractionStridePipelines[i];
        if (entry.valid && entry.vertexStride == vertexStride)
        {
            return true;
        }
    }

    if (m_impl->bindlessRefractionStridePipelineCount >= kMaxStridePipelineVariants)
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "Refraction bindless stride pipeline cache full (%u variants)",
            kMaxStridePipelineVariants);
        return false;
    }

    GraphicsPipelineDesc pipeDesc{};
    pipeDesc.vertexShader = &m_impl->bindlessVert;
    pipeDesc.fragmentShader = &m_impl->transparentRefractionFrag;
    pipeDesc.topology = PrimitiveTopology::TriangleList;
    pipeDesc.raster.cullMode = CullMode::None;
    pipeDesc.raster.frontFace = FrontFace::CounterClockwise;
    pipeDesc.depthStencil.depthTestEnable = true;
    pipeDesc.depthStencil.depthWriteEnable = false;
    pipeDesc.depthStencil.depthCompareOp = CompareOp::GreaterOrEqual;
    pipeDesc.blend.blendEnable = true;
    pipeDesc.blend.srcColorFactor = BlendFactor::SrcAlpha;
    pipeDesc.blend.dstColorFactor = BlendFactor::OneMinusSrcAlpha;
    pipeDesc.blend.colorBlendOp = BlendOp::Add;
    pipeDesc.blend.srcAlphaFactor = BlendFactor::One;
    pipeDesc.blend.dstAlphaFactor = BlendFactor::OneMinusSrcAlpha;
    pipeDesc.blend.alphaBlendOp = BlendOp::Add;
    pipeDesc.colorFormat = kSceneHdrFormat;
    pipeDesc.depthFormat = VK_FORMAT_D32_SFLOAT;
    pipeDesc.vertexBindingStride = vertexStride;
    pipeDesc.overridePipelineLayout = m_impl->bindless.PipelineLayout();

    CachedPipeline pipeline = m_impl->pipeline.CreateGraphicsPipeline(pipeDesc);
    if (pipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "Failed to create refraction bindless pipeline variant for stride %u",
            vertexStride);
        return false;
    }

    auto& slot = m_impl->bindlessRefractionStridePipelines[m_impl->bindlessRefractionStridePipelineCount++];
    slot.vertexStride = vertexStride;
    slot.pipeline = pipeline;
    slot.valid = true;
    return true;
}

bool Renderer::EnsureGBufferStridePipeline(u32 vertexStride)
{
    if (!m_impl->bindlessReady)
    {
        return false;
    }

    if (vertexStride == 0 || vertexStride == kBindlessVertexStride)
    {
        return true;
    }

    for (u32 i = 0; i < m_impl->gbufferStridePipelineCount; ++i)
    {
        const auto& entry = m_impl->gbufferStridePipelines[i];
        if (entry.valid && entry.vertexStride == vertexStride)
        {
            return true;
        }
    }

    if (m_impl->gbufferStridePipelineCount >= kMaxStridePipelineVariants)
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "GBuffer stride pipeline cache full (%u variants)",
            kMaxStridePipelineVariants);
        return false;
    }

    GraphicsPipelineDesc pipeDesc{};
    pipeDesc.vertexShader = &m_impl->bindlessVert;
    pipeDesc.fragmentShader = &m_impl->gbufferFrag;
    pipeDesc.topology = PrimitiveTopology::TriangleList;
    pipeDesc.raster.cullMode = CullMode::None;
    pipeDesc.raster.frontFace = FrontFace::CounterClockwise;
    pipeDesc.depthStencil.depthTestEnable = true;
    pipeDesc.depthStencil.depthWriteEnable = true;
    pipeDesc.depthStencil.depthCompareOp = CompareOp::GreaterOrEqual;
    pipeDesc.blend.blendEnable = false;
    pipeDesc.colorAttachmentCount = 6;
    pipeDesc.colorFormats[0] = VK_FORMAT_R8G8B8A8_UNORM;
    pipeDesc.colorFormats[1] = VK_FORMAT_R8G8B8A8_UNORM;
    pipeDesc.colorFormats[2] = VK_FORMAT_R8_UNORM;
    pipeDesc.colorFormats[3] = VK_FORMAT_R8_UNORM;
    pipeDesc.colorFormats[4] = VK_FORMAT_R8G8B8A8_UNORM;
    pipeDesc.colorFormats[5] = VK_FORMAT_R8G8_UNORM;
    pipeDesc.depthFormat = VK_FORMAT_D32_SFLOAT;
    pipeDesc.sampleCount = m_impl->gbufferSampleCount;
    pipeDesc.vertexBindingStride = vertexStride;
    pipeDesc.overridePipelineLayout = m_impl->bindless.PipelineLayout();

    CachedPipeline pipeline = m_impl->pipeline.CreateGraphicsPipeline(pipeDesc);
    if (pipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "Failed to create GBuffer pipeline variant for stride %u",
            vertexStride);
        return false;
    }

    auto& slot = m_impl->gbufferStridePipelines[m_impl->gbufferStridePipelineCount++];
    slot.vertexStride = vertexStride;
    slot.pipeline = pipeline;
    slot.valid = true;
    return true;
}

bool Renderer::EnsureShadowStridePipeline(u32 vertexStride)
{
    if (!m_impl->shadowReady)
    {
        return true;
    }

    if (vertexStride == 0 || vertexStride == kBindlessVertexStride)
    {
        return true;
    }

    for (u32 i = 0; i < m_impl->shadowStridePipelineCount; ++i)
    {
        const auto& entry = m_impl->shadowStridePipelines[i];
        if (entry.valid && entry.vertexStride == vertexStride)
        {
            return true;
        }
    }

    if (m_impl->shadowStridePipelineCount >= kMaxStridePipelineVariants)
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "Shadow stride pipeline cache full (%u variants)",
            kMaxStridePipelineVariants);
        return false;
    }

    GraphicsPipelineDesc shadowDesc{};
    shadowDesc.vertexShader   = &m_impl->shadowVert;
    shadowDesc.fragmentShader = &m_impl->shadowFrag;
    shadowDesc.colorFormat    = VK_FORMAT_UNDEFINED;
    shadowDesc.depthFormat    = VK_FORMAT_D32_SFLOAT;
    shadowDesc.raster.cullMode   = CullMode::Front;
    shadowDesc.raster.depthBias  = true;
    shadowDesc.depthStencil.depthTestEnable  = true;
    shadowDesc.depthStencil.depthWriteEnable = true;
    shadowDesc.depthStencil.depthCompareOp   = CompareOp::LessOrEqual;
    shadowDesc.vertexBindingStride           = vertexStride;
    shadowDesc.overridePipelineLayout = m_impl->bindless.PipelineLayout();

    CachedPipeline pipeline = m_impl->pipeline.CreateGraphicsPipeline(shadowDesc);
    if (pipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "Failed to create shadow pipeline variant for stride %u",
            vertexStride);
        return false;
    }

    auto& slot = m_impl->shadowStridePipelines[m_impl->shadowStridePipelineCount++];
    slot.vertexStride = vertexStride;
    slot.pipeline     = pipeline;
    slot.valid        = true;
    return true;
}

bool Renderer::EnsureSelectionIdStridePipeline(u32 vertexStride)
{
    if (!m_impl->bindlessReady)
    {
        return false;
    }

    if (vertexStride == 0 || vertexStride == kBindlessVertexStride)
    {
        return true;
    }

    for (u32 i = 0; i < m_impl->selectionIdStridePipelineCount; ++i)
    {
        const auto& entry = m_impl->selectionIdStridePipelines[i];
        if (entry.valid && entry.vertexStride == vertexStride)
        {
            return true;
        }
    }

    if (m_impl->selectionIdStridePipelineCount >= kMaxStridePipelineVariants)
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "Selection ID stride pipeline cache full (%u variants)",
            kMaxStridePipelineVariants);
        return false;
    }

    GraphicsPipelineDesc pipeDesc{};
    pipeDesc.vertexShader = &m_impl->bindlessVert;
    pipeDesc.fragmentShader = &m_impl->selectionIdFrag;
    pipeDesc.topology = PrimitiveTopology::TriangleList;
    pipeDesc.raster.cullMode = CullMode::None;
    pipeDesc.raster.frontFace = FrontFace::CounterClockwise;
    pipeDesc.depthStencil.depthTestEnable = true;
    pipeDesc.depthStencil.depthWriteEnable = true;
    pipeDesc.depthStencil.depthCompareOp = CompareOp::GreaterOrEqual;
    pipeDesc.blend.blendEnable = false;
    pipeDesc.colorFormat = VK_FORMAT_R8G8B8A8_UNORM;
    pipeDesc.depthFormat = VK_FORMAT_D32_SFLOAT;
    pipeDesc.vertexBindingStride = vertexStride;
    pipeDesc.overridePipelineLayout = m_impl->bindless.PipelineLayout();

    CachedPipeline pipeline = m_impl->pipeline.CreateGraphicsPipeline(pipeDesc);
    if (pipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "Failed to create selection ID pipeline variant for stride %u",
            vertexStride);
        return false;
    }

    auto& slot = m_impl->selectionIdStridePipelines[m_impl->selectionIdStridePipelineCount++];
    slot.vertexStride = vertexStride;
    slot.pipeline = pipeline;
    slot.valid = true;
    return true;
}

bool Renderer::EnsureSelectionMaskStridePipeline(u32 vertexStride)
{
    if (!m_impl->bindlessReady)
    {
        return false;
    }

    if (vertexStride == 0 || vertexStride == kBindlessVertexStride)
    {
        return true;
    }

    for (u32 i = 0; i < m_impl->selectionMaskStridePipelineCount; ++i)
    {
        const auto& entry = m_impl->selectionMaskStridePipelines[i];
        if (entry.valid && entry.vertexStride == vertexStride)
        {
            return true;
        }
    }

    if (m_impl->selectionMaskStridePipelineCount >= kMaxStridePipelineVariants)
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "Selection mask stride pipeline cache full (%u variants)",
            kMaxStridePipelineVariants);
        return false;
    }

    GraphicsPipelineDesc pipeDesc{};
    pipeDesc.vertexShader = &m_impl->selectionMaskVert;
    pipeDesc.fragmentShader = &m_impl->selectionMaskFrag;
    pipeDesc.topology = PrimitiveTopology::TriangleList;
    pipeDesc.raster.cullMode = CullMode::Back;
    pipeDesc.raster.frontFace = FrontFace::CounterClockwise;
    pipeDesc.depthStencil.depthTestEnable = true;
    pipeDesc.depthStencil.depthWriteEnable = false;
    pipeDesc.depthStencil.depthCompareOp = CompareOp::Equal;
    pipeDesc.blend.blendEnable = false;
    pipeDesc.colorFormat = VK_FORMAT_R8_UNORM;
    pipeDesc.depthFormat = VK_FORMAT_D32_SFLOAT;
    pipeDesc.vertexBindingStride = vertexStride;
    pipeDesc.overridePipelineLayout = m_impl->bindless.PipelineLayout();

    CachedPipeline pipeline = m_impl->pipeline.CreateGraphicsPipeline(pipeDesc);
    if (pipeline.pipeline == VK_NULL_HANDLE)
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "Failed to create selection mask pipeline variant for stride %u",
            vertexStride);
        return false;
    }

    auto& slot = m_impl->selectionMaskStridePipelines[m_impl->selectionMaskStridePipelineCount++];
    slot.vertexStride = vertexStride;
    slot.pipeline = pipeline;
    slot.valid = true;
    return true;
}

bool Renderer::Impl::EnsureSceneMeshResident(const BindlessMeshResidentDesc& mesh,
                                             u32& outCacheIndex)
{
    outCacheIndex = kInvalidIndex;

    if (mesh.meshKey == 0 ||
        mesh.vertexData.IsEmpty() ||
        mesh.indexData.IsEmpty() ||
        mesh.vertexStride == 0 ||
        mesh.indexElementSize != sizeof(u32) ||
        (mesh.vertexData.SizeBytes() % mesh.vertexStride) != 0 ||
        (mesh.indexData.SizeBytes() % mesh.indexElementSize) != 0)
    {
        return false;
    }

    if (lastSubmittedMeshCacheIndex < sceneMeshCacheCount &&
        lastSubmittedMeshKey == mesh.meshKey &&
        sceneMeshCache[lastSubmittedMeshCacheIndex].valid)
    {
        outCacheIndex = lastSubmittedMeshCacheIndex;
        return true;
    }

    const auto it = sceneMeshCacheMap.find(mesh.meshKey);
    if (it != sceneMeshCacheMap.end() &&
        it->second < sceneMeshCacheCount &&
        sceneMeshCache[it->second].valid)
    {
        outCacheIndex = it->second;
        return true;
    }

    if (sceneMeshCacheCount >= kMaxCachedSceneMeshes)
    {
        if (!sceneMeshCacheOverflowWarned)
        {
            sceneMeshCacheOverflowWarned = true;
            GEN_LOG_WARN(Core::Log::Category::Renderer,
                "Scene mesh cache full (%u entries)", kMaxCachedSceneMeshes);
        }
        return false;
    }

    const u32 cacheIndex = sceneMeshCacheCount++;
    auto& entry = sceneMeshCache[cacheIndex];
    entry = {};

    const bool requestSharedIndexBuffer = mesh.sharedIndexBufferKey != 0u;
    SharedIndexBufferEntry* sharedIndexEntry = nullptr;
    if (requestSharedIndexBuffer)
    {
        const auto sharedIt = sharedIndexBufferCacheMap.find(mesh.sharedIndexBufferKey);
        if (sharedIt != sharedIndexBufferCacheMap.end()
            && sharedIt->second < sharedIndexBufferCacheCount
            && sharedIndexBufferCache[sharedIt->second].valid)
        {
            sharedIndexEntry = &sharedIndexBufferCache[sharedIt->second];
        }
    }

    vkResetCommandPool(device.Device(), uploadCommandPool, 0);

    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool        = uploadCommandPool;
    allocInfo.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = 1;

    VkCommandBuffer uploadCmd = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(device.Device(), &allocInfo, &uploadCmd) != VK_SUCCESS)
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer, "Failed to allocate scene mesh upload command buffer");
        entry = {};
        --sceneMeshCacheCount;
        return false;
    }

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(uploadCmd, &beginInfo) != VK_SUCCESS)
    {
        vkFreeCommandBuffers(device.Device(), uploadCommandPool, 1, &uploadCmd);
        GEN_LOG_WARN(Core::Log::Category::Renderer, "Failed to begin scene mesh upload command buffer");
        entry = {};
        --sceneMeshCacheCount;
        return false;
    }

    entry.vertexBuffer = memory.CreateBufferWithData(
        mesh.vertexData.Data(),
        mesh.vertexData.SizeBytes(),
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR,
        uploadCmd);

    bool createdSharedIndexBuffer = false;
    if (sharedIndexEntry != nullptr)
    {
        entry.indexBuffer = sharedIndexEntry->indexBuffer;
        entry.usesSharedIndexBuffer = true;
    }
    else
    {
        entry.indexBuffer = memory.CreateBufferWithData(
            mesh.indexData.Data(),
            mesh.indexData.SizeBytes(),
            VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
            VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR,
            uploadCmd);
        createdSharedIndexBuffer = requestSharedIndexBuffer;
    }

    if (vkEndCommandBuffer(uploadCmd) != VK_SUCCESS)
    {
        vkFreeCommandBuffers(device.Device(), uploadCommandPool, 1, &uploadCmd);
        if (entry.vertexBuffer.buffer != VK_NULL_HANDLE)
        {
            memory.DestroyBuffer(entry.vertexBuffer);
        }
        if (entry.indexBuffer.buffer != VK_NULL_HANDLE && !entry.usesSharedIndexBuffer)
        {
            memory.DestroyBuffer(entry.indexBuffer);
        }
        entry = {};
        --sceneMeshCacheCount;
        GEN_LOG_WARN(Core::Log::Category::Renderer, "Failed to end scene mesh upload command buffer");
        return false;
    }

    VkSubmitInfo submitInfo{};
    submitInfo.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers    = &uploadCmd;
    if (vkQueueSubmit(device.GraphicsQueue(), 1, &submitInfo, VK_NULL_HANDLE) != VK_SUCCESS)
    {
        vkFreeCommandBuffers(device.Device(), uploadCommandPool, 1, &uploadCmd);
        if (entry.vertexBuffer.buffer != VK_NULL_HANDLE)
        {
            memory.DestroyBuffer(entry.vertexBuffer);
        }
        if (entry.indexBuffer.buffer != VK_NULL_HANDLE && !entry.usesSharedIndexBuffer)
        {
            memory.DestroyBuffer(entry.indexBuffer);
        }
        entry = {};
        --sceneMeshCacheCount;
        GEN_LOG_WARN(Core::Log::Category::Renderer, "Failed to submit scene mesh upload command buffer");
        return false;
    }
    WarnQueueWaitIdleDuringFrame("GetOrCreateSceneMeshResident");
    vkQueueWaitIdle(device.GraphicsQueue());
    memory.FlushDeferredBufferDestroys();
    vkFreeCommandBuffers(device.Device(), uploadCommandPool, 1, &uploadCmd);

    if (entry.vertexBuffer.buffer == VK_NULL_HANDLE || entry.indexBuffer.buffer == VK_NULL_HANDLE)
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer, "Failed to upload scene mesh");
        if (entry.vertexBuffer.buffer != VK_NULL_HANDLE)
        {
            memory.DestroyBuffer(entry.vertexBuffer);
        }
        if (entry.indexBuffer.buffer != VK_NULL_HANDLE && !entry.usesSharedIndexBuffer)
        {
            memory.DestroyBuffer(entry.indexBuffer);
        }
        entry = {};
        --sceneMeshCacheCount;
        return false;
    }

    if (createdSharedIndexBuffer)
    {
        if (sharedIndexBufferCacheCount >= kMaxCachedSceneMeshes)
        {
            memory.DestroyBuffer(entry.vertexBuffer);
            if (entry.indexBuffer.buffer != VK_NULL_HANDLE)
            {
                memory.DestroyBuffer(entry.indexBuffer);
            }
            entry = {};
            --sceneMeshCacheCount;
            return false;
        }

        const u32 sharedIndexCacheIndex = sharedIndexBufferCacheCount++;
        SharedIndexBufferEntry& newSharedEntry = sharedIndexBufferCache[sharedIndexCacheIndex];
        newSharedEntry = {};
        newSharedEntry.sharedIndexBufferKey = mesh.sharedIndexBufferKey;
        newSharedEntry.indexBuffer = entry.indexBuffer;
        newSharedEntry.indexElementSize = mesh.indexElementSize;
        newSharedEntry.indexCount = static_cast<u32>(mesh.indexData.SizeBytes() / mesh.indexElementSize);
        newSharedEntry.valid = true;
        sharedIndexBufferCacheMap[mesh.sharedIndexBufferKey] = sharedIndexCacheIndex;

        entry.usesSharedIndexBuffer = true;
        entry.sharedIndexBufferKey = mesh.sharedIndexBufferKey;
    }
    else if (requestSharedIndexBuffer && sharedIndexEntry != nullptr)
    {
        entry.usesSharedIndexBuffer = true;
        entry.sharedIndexBufferKey = mesh.sharedIndexBufferKey;
    }

    entry.meshKey = mesh.meshKey;
    entry.vertexStride = mesh.vertexStride;
    entry.vertexCount = static_cast<u32>(mesh.vertexData.SizeBytes() / mesh.vertexStride);
    entry.indexCount = static_cast<u32>(mesh.indexData.SizeBytes() / mesh.indexElementSize);
    if (entry.usesSharedIndexBuffer && sharedIndexEntry != nullptr)
    {
        entry.indexCount = sharedIndexEntry->indexCount;
    }
    entry.valid = true;

    sceneMeshCacheMap[mesh.meshKey] = cacheIndex;
    outCacheIndex = cacheIndex;
    return true;
}

void Renderer::Impl::InvalidateSceneMeshResident(u64 meshKey)
{
    if (meshKey == 0)
    {
        return;
    }

    const auto it = sceneMeshCacheMap.find(meshKey);
    if (it == sceneMeshCacheMap.end() || it->second >= sceneMeshCacheCount)
    {
        if (lastSubmittedMeshKey == meshKey)
        {
            lastSubmittedMeshKey = 0;
            lastSubmittedMeshCacheIndex = kInvalidIndex;
        }
        return;
    }

    const u32 cacheIndex = it->second;
    SceneMeshCacheEntry& entry = sceneMeshCache[cacheIndex];
    if (entry.valid)
    {
        if (entry.indexBuffer.buffer != VK_NULL_HANDLE && !entry.usesSharedIndexBuffer)
        {
            RetireBuffer(retireFrameIndex, entry.indexBuffer);
        }
        if (entry.vertexBuffer.buffer != VK_NULL_HANDLE)
        {
            RetireBuffer(retireFrameIndex, entry.vertexBuffer);
        }
    }

    sceneMeshCacheMap.erase(it);

    const u32 lastIndex = sceneMeshCacheCount - 1u;
    if (cacheIndex != lastIndex)
    {
        sceneMeshCache[cacheIndex] = sceneMeshCache[lastIndex];
        if (sceneMeshCache[cacheIndex].valid)
        {
            sceneMeshCacheMap[sceneMeshCache[cacheIndex].meshKey] = cacheIndex;
        }
    }

    sceneMeshCache[lastIndex] = {};
    --sceneMeshCacheCount;

    if (lastSubmittedMeshKey == meshKey || lastSubmittedMeshCacheIndex == cacheIndex || lastSubmittedMeshCacheIndex == lastIndex)
    {
        lastSubmittedMeshKey = 0;
        lastSubmittedMeshCacheIndex = kInvalidIndex;
    }
}

u32 Renderer::UploadBoneMatrices(Span<const Mat4x4> boneMatrices)
{
    GEN_ASSERT(m_isInitialized, "Renderer not initialized");

    if (!m_impl->bindlessReady || boneMatrices.IsEmpty())
    {
        return kInvalidBonePaletteOffset;
    }

    const u32 count = static_cast<u32>(boneMatrices.Size());
    if (count > kMaxBoneMatricesPerFrame)
    {
        return kInvalidBonePaletteOffset;
    }

    if (m_impl->sceneGpuBoneMatrixCount > kMaxBoneMatricesPerFrame - count)
    {
        return kInvalidBonePaletteOffset;
    }

    const u32 offset = m_impl->sceneGpuBoneMatrixCount;
    std::memcpy(
        &m_impl->sceneGpuBoneMatrices[offset],
        boneMatrices.Data(),
        sizeof(Mat4x4) * count);
    m_impl->sceneGpuBoneMatrixCount += count;
    return offset;
}

bool Renderer::EnsureBindlessMeshResident(const BindlessMeshResidentDesc& mesh)
{
    GEN_ASSERT(m_isInitialized, "Renderer not initialized");

    if (!m_impl->bindlessReady)
    {
        return false;
    }

    u32 cacheIndex = kInvalidIndex;
    return m_impl->EnsureSceneMeshResident(mesh, cacheIndex);
}

void Renderer::InvalidateBindlessMeshResident(u64 meshKey)
{
    GEN_ASSERT(m_isInitialized, "Renderer not initialized");

    if (!m_impl->bindlessReady)
    {
        return;
    }

    m_impl->InvalidateSceneMeshResident(meshKey);
}

void Renderer::SubmitBindlessMeshDraw(const BindlessMeshDrawDesc& draw)
{
    GEN_ASSERT(m_isInitialized, "Renderer not initialized");

    if (!m_impl->bindlessReady)
    {
        return;
    }

    if (draw.indexCount == 0)
    {
        return;
    }

    const bool useSkinning = draw.enableSkinning
        && draw.vertexStride >= kSkinnedVertexStride
        && draw.boneCount > 0
        && draw.boneCount <= kMaxBoneMatricesPerFrame
        && draw.bonePaletteOffset != kInvalidBonePaletteOffset
        && draw.bonePaletteOffset <= (kMaxBoneMatricesPerFrame - draw.boneCount);

    BindlessMeshResidentDesc residentMesh{};
    residentMesh.meshKey = draw.meshKey;
    residentMesh.sharedIndexBufferKey = draw.sharedIndexBufferKey;
    residentMesh.vertexData = draw.vertexData;
    residentMesh.indexData = draw.indexData;
    residentMesh.vertexStride = draw.vertexStride;
    residentMesh.indexElementSize = draw.indexElementSize;

    u32 cacheIndex = kInvalidIndex;
    if (!m_impl->EnsureSceneMeshResident(residentMesh, cacheIndex))
    {
        return;
    }

    m_impl->lastSubmittedMeshKey = draw.meshKey;
    m_impl->lastSubmittedMeshCacheIndex = cacheIndex;

    {
        const auto& entry = m_impl->sceneMeshCache[cacheIndex];
        if (!entry.valid || draw.indexOffset > entry.indexCount ||
            draw.indexCount > (entry.indexCount - draw.indexOffset))
        {
            return;
        }

        if (entry.valid && entry.vertexStride != kBindlessVertexStride)
        {
            static_cast<void>(EnsureBindlessStridePipeline(entry.vertexStride));
            if (draw.useTerrainPipeline)
            {
                static_cast<void>(EnsureTerrainStridePipeline(entry.vertexStride));
            }
            static_cast<void>(EnsureBindlessRefractionStridePipeline(entry.vertexStride));
            static_cast<void>(EnsureBindlessTransparentStridePipeline(entry.vertexStride));
            static_cast<void>(EnsureGBufferStridePipeline(entry.vertexStride));
            static_cast<void>(EnsureShadowStridePipeline(entry.vertexStride));
            static_cast<void>(EnsureSelectionIdStridePipeline(entry.vertexStride));
            static_cast<void>(EnsureSelectionMaskStridePipeline(entry.vertexStride));
        }
    }

    Impl::SceneDrawItem* targetQueue = m_impl->sceneDrawQueue;
    u32* targetCount = &m_impl->sceneDrawCount;
    bool* targetOverflowWarned = &m_impl->sceneDrawQueueOverflowWarned;
    const char* queueLabel = "Scene";
    if (draw.isFoliage)
    {
        if (draw.grassRenderEnabled)
        {
            targetQueue = m_impl->grassDrawQueue;
            targetCount = &m_impl->grassDrawCount;
            targetOverflowWarned = &m_impl->grassDrawQueueOverflowWarned;
            queueLabel = "Grass";
        }
        else
        {
            targetQueue = m_impl->foliageDrawQueue;
            targetCount = &m_impl->foliageDrawCount;
            targetOverflowWarned = &m_impl->foliageDrawQueueOverflowWarned;
            queueLabel = "Foliage";
        }
    }

    if (*targetCount >= kMaxSceneDrawsPerFrame)
    {
        if (!*targetOverflowWarned)
        {
            *targetOverflowWarned = true;
            GEN_LOG_WARN(Core::Log::Category::Renderer,
                "%s draw queue full (%u draws/frame)", queueLabel, kMaxSceneDrawsPerFrame);
        }
        return;
    }

    const u32 queuedIndex = (*targetCount)++;
    auto& queued = targetQueue[queuedIndex];
    queued.meshCacheIndex = cacheIndex;
    queued.indexOffset = draw.indexOffset;
    queued.indexCount = draw.indexCount;
    queued.castShadows = draw.castShadows;
    queued.isFoliage = draw.isFoliage;
    queued.enableSkinning = useSkinning;
    queued.bonePaletteOffset = useSkinning ? draw.bonePaletteOffset : 0u;
    queued.boneCount = useSkinning ? draw.boneCount : 0u;
    queued.model = draw.model;
    const Vec3 drawWorldPosition = draw.model.GetTranslation();
    const f32 transparentSortDistanceSq = drawWorldPosition.DistanceSquared(m_impl->cameraPosition);
    queued.transparentSortDistanceSq = std::isfinite(transparentSortDistanceSq) ? transparentSortDistanceSq : 0.0f;
    queued.rayTracingModel = draw.rayTracingModel;
    queued.hasRayTracingModelOverride = draw.hasRayTracingModelOverride;
    queued.textureIndex = draw.textureIndex;
    queued.baseColor = draw.baseColor;
    queued.materialType = static_cast<u32>(draw.materialType);
    queued.roughness = draw.roughness;
    queued.specular = draw.specular;
    queued.metallic = draw.metallic;
    queued.twoSided = draw.twoSided;
    queued.alphaType = static_cast<u32>(draw.alphaType);
    queued.alphaCutoff = draw.alphaCutoff;
    queued.uvType = static_cast<u32>(draw.uvType);
    queued.uvTiling = draw.uvTiling;
    queued.uvOffset = draw.uvOffset;
    queued.uvScrollSpeed = draw.uvScrollSpeed;
    queued.uvRotationSpeed = draw.uvRotationSpeed;
    queued.emissiveColor = draw.emissiveColor;
    queued.emissiveIntensity = draw.emissiveIntensity;
    queued.emissiveTextureIndex = draw.emissiveTextureIndex;
    queued.windEnabled = draw.windEnabled;
    queued.windDistributionType = static_cast<u32>(draw.windDistributionType);
    queued.windAmplitude = draw.windAmplitude;
    queued.windFrequency = draw.windFrequency;
    queued.windStiffness = draw.windStiffness;
    queued.windGustStrength = draw.windGustStrength;
    queued.foliageGradientEnabled = draw.foliageGradientEnabled;
    queued.foliageRootColor = draw.foliageRootColor;
    queued.foliageTipColor = draw.foliageTipColor;
    queued.foliageGradientStrength = draw.foliageGradientStrength;
    queued.foliageAlbedoInfluence = draw.foliageAlbedoInfluence;
    queued.useTerrainPipeline = draw.useTerrainPipeline;
    queued.terrainPaintLayerCount = std::min(draw.terrainPaintLayerCount, BindlessMeshDrawDesc::kMaxTerrainPaintLayers);
    queued.terrainSplatMapCount = std::min(draw.terrainSplatMapCount, BindlessMeshDrawDesc::kMaxTerrainSplatMaps);
    std::memcpy(
        queued.terrainSplatTextureIndices,
        draw.terrainSplatTextureIndices,
        sizeof(queued.terrainSplatTextureIndices));
    std::memcpy(
        queued.terrainLayerAlbedoTextureIndices,
        draw.terrainLayerAlbedoTextureIndices,
        sizeof(queued.terrainLayerAlbedoTextureIndices));
    std::memcpy(
        queued.terrainLayerNormalTextureIndices,
        draw.terrainLayerNormalTextureIndices,
        sizeof(queued.terrainLayerNormalTextureIndices));
    std::memcpy(
        queued.terrainLayerOrmTextureIndices,
        draw.terrainLayerOrmTextureIndices,
        sizeof(queued.terrainLayerOrmTextureIndices));
    std::memcpy(
        queued.terrainLayerBaseColors,
        draw.terrainLayerBaseColors,
        sizeof(queued.terrainLayerBaseColors));
    std::memcpy(
        queued.terrainLayerTiling,
        draw.terrainLayerTiling,
        sizeof(queued.terrainLayerTiling));
    queued.grassRenderEnabled = draw.grassRenderEnabled;
    queued.grassShaderAssetHigh = draw.grassShaderAssetHigh;
    queued.grassShaderAssetLow = draw.grassShaderAssetLow;
    queued.grassFloatCount = std::min(draw.grassFloatCount, BindlessMeshDrawDesc::kMaxGrassFloatParameters);
    std::memcpy(
        queued.grassFloatValues,
        draw.grassFloatValues,
        sizeof(queued.grassFloatValues));
    queued.grassVectorCount = std::min(draw.grassVectorCount, BindlessMeshDrawDesc::kMaxGrassVectorParameters);
    std::memcpy(
        queued.grassVectorValues,
        draw.grassVectorValues,
        sizeof(queued.grassVectorValues));
    queued.grassTextureCount = std::min(draw.grassTextureCount, BindlessMeshDrawDesc::kMaxGrassTextureParameters);
    std::memcpy(
        queued.grassTextureIndices,
        draw.grassTextureIndices,
        sizeof(queued.grassTextureIndices));

    queued.debugDrawMode = static_cast<u32>(draw.debugDrawMode);
    queued.editorSelectionObjectId = draw.editorSelectionObjectId;
    queued.editorSelectionFlags = draw.editorSelectionFlags;

    if (kEnableSubmeshDebugLogs)
    {
        static u64 s_lastMeshKey = 0;
        static u32 s_lastIndexOffset = 0;
        static u32 s_lastIndexCount = 0;
        static u32 s_lastMaterialType = 0;

        const bool isNewTuple = (s_lastMeshKey != draw.meshKey)
            || (s_lastIndexOffset != draw.indexOffset)
            || (s_lastIndexCount != draw.indexCount)
            || (s_lastMaterialType != static_cast<u32>(draw.materialType));
        if (isNewTuple)
        {
            s_lastMeshKey = draw.meshKey;
            s_lastIndexOffset = draw.indexOffset;
            s_lastIndexCount = draw.indexCount;
            s_lastMaterialType = static_cast<u32>(draw.materialType);

         //   GEN_LOG_INFO(
           //     Core::Log::Category::Renderer,
          //      "[SubmeshDebug] submit meshKey=%llu firstIndex=%u indexCount=%u tex=%u matType=%u",
           //     static_cast<unsigned long long>(draw.meshKey),
           //     draw.indexOffset,
           //     draw.indexCount,
           //     draw.textureIndex,
           //     static_cast<u32>(draw.materialType));
        }
    }
}

void Renderer::SubmitBindlessTerrainDraw(const BindlessMeshDrawDesc& draw)
{
    BindlessMeshDrawDesc terrainDraw = draw;
    terrainDraw.useTerrainPipeline = true;

    SubmitBindlessMeshDraw(terrainDraw);
}

void Renderer::SubmitBindlessFoliageDraw(const BindlessMeshDrawDesc& draw)
{
    BindlessMeshDrawDesc foliageDraw = draw;
    foliageDraw.isFoliage = true;
    foliageDraw.grassRenderEnabled = false;
    SubmitBindlessMeshDraw(foliageDraw);
}

void Renderer::SubmitBindlessGrassDraw(const BindlessMeshDrawDesc& draw)
{
    const Mat4x4 instanceTransform = draw.model;
    GrassRenderBatchDesc batch{};
    batch.meshKey = draw.meshKey;
    batch.vertexData = draw.vertexData;
    batch.indexData = draw.indexData;
    batch.vertexStride = draw.vertexStride;
    batch.indexElementSize = draw.indexElementSize;
    batch.sharedIndexBufferKey = draw.sharedIndexBufferKey;
    batch.textureIndex = draw.textureIndex;
    batch.baseColor = draw.baseColor;
    batch.materialType = draw.materialType;
    batch.roughness = draw.roughness;
    batch.specular = draw.specular;
    batch.metallic = draw.metallic;
    batch.twoSided = draw.twoSided;
    batch.alphaType = draw.alphaType;
    batch.alphaCutoff = draw.alphaCutoff;
    batch.uvType = draw.uvType;
    batch.uvTiling = draw.uvTiling;
    batch.uvOffset = draw.uvOffset;
    batch.uvScrollSpeed = draw.uvScrollSpeed;
    batch.uvRotationSpeed = draw.uvRotationSpeed;
    batch.emissiveColor = draw.emissiveColor;
    batch.emissiveIntensity = draw.emissiveIntensity;
    batch.emissiveTextureIndex = draw.emissiveTextureIndex;
    batch.windEnabled = draw.windEnabled;
    batch.windDistributionType = draw.windDistributionType;
    batch.windAmplitude = draw.windAmplitude;
    batch.windFrequency = draw.windFrequency;
    batch.windStiffness = draw.windStiffness;
    batch.windGustStrength = draw.windGustStrength;
    batch.foliageGradientEnabled = draw.foliageGradientEnabled;
    batch.foliageRootColor = draw.foliageRootColor;
    batch.foliageTipColor = draw.foliageTipColor;
    batch.foliageGradientStrength = draw.foliageGradientStrength;
    batch.foliageAlbedoInfluence = draw.foliageAlbedoInfluence;
    batch.grassShaderAssetHigh = draw.grassShaderAssetHigh;
    batch.grassShaderAssetLow = draw.grassShaderAssetLow;
    batch.grassFloatCount = draw.grassFloatCount;
    std::memcpy(batch.grassFloatValues, draw.grassFloatValues, sizeof(batch.grassFloatValues));
    batch.grassVectorCount = draw.grassVectorCount;
    std::memcpy(batch.grassVectorValues, draw.grassVectorValues, sizeof(batch.grassVectorValues));
    batch.grassTextureCount = draw.grassTextureCount;
    std::memcpy(batch.grassTextureIndices, draw.grassTextureIndices, sizeof(batch.grassTextureIndices));
    batch.indexCount = draw.indexCount;
    batch.firstIndex = draw.indexOffset;
    batch.vertexOffset = 0;
    batch.castShadows = draw.castShadows;
    batch.instances = Span<const Mat4x4>(&instanceTransform, 1u);
    SubmitGrassBatch(batch);
}

void Renderer::SubmitGrassBatch(const GrassRenderBatchDesc& batch)
{
    FoliageHismDrawDesc hismDraw{};
    const u64 compatBatchKey = BuildGrassCompatBatchKey(batch);
    hismDraw.batchKey = (batch.batchKey != 0ull) ? batch.batchKey : compatBatchKey;
    const Span<const Mat4x4> batchInstances = batch.instances;
    hismDraw.uploadRevision = (batch.uploadRevision != 0ull)
        ? batch.uploadRevision
        : BuildGrassInstanceRevision(batchInstances, hismDraw.batchKey);
    hismDraw.meshHandle = batch.meshHandle;
    hismDraw.materialHandle = batch.materialHandle;
    hismDraw.shaderHandle = batch.shaderHandle;
    hismDraw.meshKey = batch.meshKey;
    hismDraw.vertexData = batch.vertexData;
    hismDraw.indexData = batch.indexData;
    hismDraw.vertexStride = batch.vertexStride;
    hismDraw.indexElementSize = batch.indexElementSize;
    hismDraw.sharedIndexBufferKey = batch.sharedIndexBufferKey;
    hismDraw.textureIndex = batch.textureIndex;
    hismDraw.baseColor = batch.baseColor;
    hismDraw.materialType = batch.materialType;
    hismDraw.roughness = batch.roughness;
    hismDraw.specular = batch.specular;
    hismDraw.metallic = batch.metallic;
    hismDraw.twoSided = batch.twoSided;
    hismDraw.alphaType = batch.alphaType;
    hismDraw.alphaCutoff = batch.alphaCutoff;
    hismDraw.uvType = batch.uvType;
    hismDraw.uvTiling = batch.uvTiling;
    hismDraw.uvOffset = batch.uvOffset;
    hismDraw.uvScrollSpeed = batch.uvScrollSpeed;
    hismDraw.uvRotationSpeed = batch.uvRotationSpeed;
    hismDraw.emissiveColor = batch.emissiveColor;
    hismDraw.emissiveIntensity = batch.emissiveIntensity;
    hismDraw.emissiveTextureIndex = batch.emissiveTextureIndex;
    hismDraw.windEnabled = batch.windEnabled;
    hismDraw.windDistributionType = batch.windDistributionType;
    hismDraw.windAmplitude = batch.windAmplitude;
    hismDraw.windFrequency = batch.windFrequency;
    hismDraw.windStiffness = batch.windStiffness;
    hismDraw.windGustStrength = batch.windGustStrength;
    hismDraw.foliageGradientEnabled = batch.foliageGradientEnabled;
    hismDraw.foliageRootColor = batch.foliageRootColor;
    hismDraw.foliageTipColor = batch.foliageTipColor;
    hismDraw.foliageGradientStrength = batch.foliageGradientStrength;
    hismDraw.foliageAlbedoInfluence = batch.foliageAlbedoInfluence;
    hismDraw.debugDisableWind = batch.debugDisableWind;
    hismDraw.debugForceSimpleWind = batch.debugForceSimpleWind;
    hismDraw.grassRenderEnabled = true;
    hismDraw.grassShaderAssetHigh = batch.grassShaderAssetHigh;
    hismDraw.grassShaderAssetLow = batch.grassShaderAssetLow;
    hismDraw.grassFloatCount = batch.grassFloatCount;
    std::memcpy(hismDraw.grassFloatValues, batch.grassFloatValues, sizeof(hismDraw.grassFloatValues));
    hismDraw.grassVectorCount = batch.grassVectorCount;
    std::memcpy(hismDraw.grassVectorValues, batch.grassVectorValues, sizeof(hismDraw.grassVectorValues));
    hismDraw.grassTextureCount = batch.grassTextureCount;
    std::memcpy(hismDraw.grassTextureIndices, batch.grassTextureIndices, sizeof(hismDraw.grassTextureIndices));
    hismDraw.instances = batchInstances;
    hismDraw.indexCount = batch.indexCount;
    hismDraw.firstIndex = batch.firstIndex;
    hismDraw.vertexOffset = batch.vertexOffset;
    hismDraw.castShadows = batch.castShadows;
    SubmitFoliageHismDraw(hismDraw);
}

void Renderer::SubmitProceduralGrassGpuBatch(const ProceduralGrassGpuBatchDesc& batch)
{
    if (!m_isInitialized || !m_impl->bindlessReady)
    {
        return;
    }

    // Reuse the existing grass batch residency/material path, but do not upload dense CPU instances.
    Mat4x4 identity = Mat4x4::Identity();
    GrassRenderBatchDesc compat = batch.draw;
    compat.instances = Span<const Mat4x4>(&identity, 1u);
    compat.uploadRevision = batch.generationRevision;
    SubmitGrassBatch(compat);

    const u64 compatBatchKey = (compat.batchKey != 0ull) ? compat.batchKey : BuildGrassCompatBatchKey(compat);
    auto storedIt = m_impl->foliageHismBatchCache.find(compatBatchKey);
    if (storedIt == m_impl->foliageHismBatchCache.end())
    {
        return;
    }

    Impl::GrassRenderBatch& storedBatch = storedIt->second;
    storedBatch.gpuProcedural = true;
    storedBatch.debugDisableWind = batch.draw.debugDisableWind;
    storedBatch.debugForceSimpleWind = batch.draw.debugForceSimpleWind;
    storedBatch.gpuPayload.dispatchChunks.assign(batch.dispatchChunks.begin(), batch.dispatchChunks.end());
    storedBatch.gpuPayload.type = batch.type;
    storedBatch.gpuPayload.terrainWorld = batch.terrainWorld;
    storedBatch.gpuPayload.terrainWidth = batch.terrainWidth;
    storedBatch.gpuPayload.terrainLength = batch.terrainLength;
    storedBatch.gpuPayload.terrainMaxHeight = batch.terrainMaxHeight;
    storedBatch.gpuPayload.cameraLocalX = batch.cameraLocalX;
    storedBatch.gpuPayload.cameraLocalZ = batch.cameraLocalZ;
    storedBatch.gpuPayload.fadeDistance = batch.fadeDistance;
    storedBatch.gpuPayload.lodStartDistance = batch.lodStartDistance;
    storedBatch.gpuPayload.lodEndDistance = batch.lodEndDistance;
    storedBatch.gpuPayload.terrainHeightTextureIndex = batch.terrainHeightTextureIndex;
    storedBatch.gpuPayload.terrainWeightTextureIndex = batch.terrainWeightTextureIndex;
    storedBatch.gpuPayload.maxGeneratedInstances = batch.maxGeneratedInstances;
    storedBatch.gpuPayload.generationRevision = batch.generationRevision;

    const u64 resourceRevision = BuildProceduralGrassDispatchRevision(batch);
    const bool resourcesDirty = storedBatch.gpuResourceRevision != resourceRevision;
    if (!resourcesDirty)
    {
        return;
    }
    storedBatch.gpuResourceRevision = resourceRevision;

    const VkDeviceSize dispatchBytes = std::max<VkDeviceSize>(
        sizeof(ProceduralGrassChunkDispatchGPU),
        sizeof(ProceduralGrassChunkDispatchGPU) * static_cast<VkDeviceSize>(storedBatch.gpuPayload.dispatchChunks.size()));
    const VkDeviceSize typeBytes = sizeof(ProceduralGrassTypeGPU);
    const VkDeviceSize chunkCount = static_cast<VkDeviceSize>(std::max<usize>(storedBatch.gpuPayload.dispatchChunks.size(), 1u));
    const VkDeviceSize counterBytes =
        sizeof(ProceduralGrassComputeCounterGPU)
        + sizeof(ProceduralGrassComputeChunkCounterGPU) * chunkCount;
    const VkDeviceSize instanceBytes = sizeof(Mat4x4) * static_cast<VkDeviceSize>(std::max(batch.maxGeneratedInstances, 1u));
    const VkDeviceSize indirectBytes = sizeof(VkDrawIndexedIndirectCommand) * chunkCount;

    auto ensureBuffer = [this](VulkanBuffer& buffer, VkDeviceSize bytes, VkBufferUsageFlags usage)
    {
        if (buffer.buffer != VK_NULL_HANDLE && buffer.size >= bytes)
        {
            return;
        }

        if (buffer.buffer != VK_NULL_HANDLE)
        {
            m_impl->RetireBuffer(m_currentFrame, buffer);
        }

        buffer = m_impl->memory.CreateBuffer(bytes, usage, MemoryLocation::HostCoherent);
    };

    ensureBuffer(
        storedBatch.gpuTileDispatchBuffer,
        dispatchBytes,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    ensureBuffer(
        storedBatch.gpuTypeBuffer,
        typeBytes,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    ensureBuffer(
        storedBatch.gpuCounterBuffer,
        counterBytes,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    ensureBuffer(
        storedBatch.instanceBuffer,
        instanceBytes,
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    ensureBuffer(
        storedBatch.gpuIndirectBuffer,
        indirectBytes,
        VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);

    auto makeFallbackImageInfo = [this]() -> VkDescriptorImageInfo
    {
        VkDescriptorImageInfo info{};
        info.sampler = m_impl->bindless.DefaultSampler();
        info.imageView = m_impl->testTexture.view;
        info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        return info;
    };

    auto resolveTextureBinding = [this, &makeFallbackImageInfo](u32 textureIndex, u32& inOutFlag) -> VkDescriptorImageInfo
    {
        VkDescriptorImageInfo info = makeFallbackImageInfo();
        if (textureIndex == kInvalidIndex)
        {
            inOutFlag = kInvalidIndex;
            return info;
        }

        VkImageView imageView = VK_NULL_HANDLE;
        VkSampler sampler = VK_NULL_HANDLE;
        VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (!m_impl->bindless.TryGetTextureBinding(textureIndex, imageView, sampler, layout))
        {
            inOutFlag = kInvalidIndex;
            return info;
        }

        info.sampler = sampler;
        info.imageView = imageView;
        info.imageLayout = layout;
        return info;
    };

    ProceduralGrassTypeGPU uploadType = storedBatch.gpuPayload.type;
    u32 terrainHeightTextureFlag = storedBatch.gpuPayload.terrainHeightTextureIndex;
    u32 terrainWeightTextureFlag = storedBatch.gpuPayload.terrainWeightTextureIndex;

    const VkDescriptorImageInfo terrainHeightImageInfo =
        resolveTextureBinding(storedBatch.gpuPayload.terrainHeightTextureIndex, terrainHeightTextureFlag);
    const VkDescriptorImageInfo terrainWeightImageInfo =
        resolveTextureBinding(storedBatch.gpuPayload.terrainWeightTextureIndex, terrainWeightTextureFlag);
    const VkDescriptorImageInfo densityMapImageInfo =
        resolveTextureBinding(storedBatch.gpuPayload.type.densityMapTextureIndex, uploadType.densityMapTextureIndex);
    const VkDescriptorImageInfo inclusionMaskImageInfo =
        resolveTextureBinding(storedBatch.gpuPayload.type.inclusionMaskTextureIndex, uploadType.inclusionMaskTextureIndex);
    const VkDescriptorImageInfo exclusionMaskImageInfo =
        resolveTextureBinding(storedBatch.gpuPayload.type.exclusionMaskTextureIndex, uploadType.exclusionMaskTextureIndex);

    storedBatch.gpuPayload.type = uploadType;
    storedBatch.gpuPayload.terrainHeightTextureIndex = terrainHeightTextureFlag;
    storedBatch.gpuPayload.terrainWeightTextureIndex = terrainWeightTextureFlag;

    if (storedBatch.gpuTileDispatchBuffer.mappedData != nullptr)
    {
        if (!storedBatch.gpuPayload.dispatchChunks.empty())
        {
            std::memcpy(
                storedBatch.gpuTileDispatchBuffer.mappedData,
                storedBatch.gpuPayload.dispatchChunks.data(),
                sizeof(ProceduralGrassChunkDispatchGPU) * storedBatch.gpuPayload.dispatchChunks.size());
        }
        else
        {
            ProceduralGrassChunkDispatchGPU dummy{};
            std::memcpy(storedBatch.gpuTileDispatchBuffer.mappedData, &dummy, sizeof(dummy));
        }
    }

    if (storedBatch.gpuTypeBuffer.mappedData != nullptr)
    {
        std::memcpy(storedBatch.gpuTypeBuffer.mappedData, &uploadType, sizeof(uploadType));
    }

    if (storedBatch.gpuCounterBuffer.mappedData != nullptr)
    {
        std::memset(storedBatch.gpuCounterBuffer.mappedData, 0, static_cast<size_t>(counterBytes));
        auto* summary = static_cast<ProceduralGrassComputeCounterGPU*>(storedBatch.gpuCounterBuffer.mappedData);
        summary->chunkCount = static_cast<u32>(storedBatch.gpuPayload.dispatchChunks.size());
    }

    if (storedBatch.gpuIndirectBuffer.mappedData != nullptr)
    {
        auto* commands = static_cast<VkDrawIndexedIndirectCommand*>(storedBatch.gpuIndirectBuffer.mappedData);
        const u32 drawCount = static_cast<u32>(storedBatch.gpuPayload.dispatchChunks.size());
        for (u32 drawIndex = 0u; drawIndex < std::max(drawCount, 1u); ++drawIndex)
        {
            VkDrawIndexedIndirectCommand cmd{};
            cmd.indexCount = storedBatch.indexCount;
            cmd.instanceCount = 0u;
            cmd.firstIndex = storedBatch.firstIndex;
            cmd.vertexOffset = storedBatch.vertexOffset;
            cmd.firstInstance = (drawIndex < drawCount)
                ? storedBatch.gpuPayload.dispatchChunks[drawIndex].chunkInstanceBaseOffset
                : 0u;
            commands[drawIndex] = cmd;
        }
    }

    storedBatch.gpuIndirectDrawCount = static_cast<u32>(storedBatch.gpuPayload.dispatchChunks.size());

    storedBatch.resolvedState.instanceBuffer = storedBatch.instanceBuffer.buffer;
    storedBatch.resolvedStateDirty = true;

    if (m_impl->proceduralGrassComputeSetLayout == VK_NULL_HANDLE
        || m_impl->proceduralGrassComputePipelineLayout == VK_NULL_HANDLE
        || m_impl->proceduralGrassComputePipeline == VK_NULL_HANDLE)
    {
        return;
    }

    if (!m_impl->proceduralGrassComputeDescriptorPool.IsInitialized())
    {
        DescriptorPoolConfig poolConfig{};
        poolConfig.maxSets = 1024u;
        poolConfig.maxStorageBuffers = 8192u;
        poolConfig.maxSampledImages = 8192u;
        if (!m_impl->proceduralGrassComputeDescriptorPool.Initialize(&m_impl->device, poolConfig))
        {
            return;
        }
    }

    if (storedBatch.gpuComputeSet == VK_NULL_HANDLE)
    {
        storedBatch.gpuComputeSet = m_impl->proceduralGrassComputeDescriptorPool.AllocateSet(
            m_impl->proceduralGrassComputeSetLayout);
    }
    if (storedBatch.gpuComputeSet == VK_NULL_HANDLE)
    {
        return;
    }

    VkDescriptorBufferInfo tileInfo{};
    tileInfo.buffer = storedBatch.gpuTileDispatchBuffer.buffer;
    tileInfo.offset = 0;
    tileInfo.range = dispatchBytes;

    VkDescriptorBufferInfo typeInfo{};
    typeInfo.buffer = storedBatch.gpuTypeBuffer.buffer;
    typeInfo.offset = 0;
    typeInfo.range = typeBytes;

    VkDescriptorBufferInfo instanceInfo{};
    instanceInfo.buffer = storedBatch.instanceBuffer.buffer;
    instanceInfo.offset = 0;
    instanceInfo.range = instanceBytes;

    VkDescriptorBufferInfo counterInfo{};
    counterInfo.buffer = storedBatch.gpuCounterBuffer.buffer;
    counterInfo.offset = 0;
    counterInfo.range = counterBytes;

    VkDescriptorBufferInfo indirectInfo{};
    indirectInfo.buffer = storedBatch.gpuIndirectBuffer.buffer;
    indirectInfo.offset = 0;
    indirectInfo.range = indirectBytes;

    VkWriteDescriptorSet writes[10]{};

    writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[0].dstSet = storedBatch.gpuComputeSet;
    writes[0].dstBinding = 0;
    writes[0].descriptorCount = 1;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[0].pBufferInfo = &tileInfo;

    writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[1].dstSet = storedBatch.gpuComputeSet;
    writes[1].dstBinding = 1;
    writes[1].descriptorCount = 1;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[1].pBufferInfo = &typeInfo;

    writes[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[2].dstSet = storedBatch.gpuComputeSet;
    writes[2].dstBinding = 2;
    writes[2].descriptorCount = 1;
    writes[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[2].pBufferInfo = &instanceInfo;

    writes[3].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[3].dstSet = storedBatch.gpuComputeSet;
    writes[3].dstBinding = 3;
    writes[3].descriptorCount = 1;
    writes[3].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[3].pBufferInfo = &counterInfo;

    writes[4].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[4].dstSet = storedBatch.gpuComputeSet;
    writes[4].dstBinding = 4;
    writes[4].descriptorCount = 1;
    writes[4].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[4].pBufferInfo = &indirectInfo;

    writes[5].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[5].dstSet = storedBatch.gpuComputeSet;
    writes[5].dstBinding = 5;
    writes[5].descriptorCount = 1;
    writes[5].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[5].pImageInfo = &terrainHeightImageInfo;

    writes[6].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[6].dstSet = storedBatch.gpuComputeSet;
    writes[6].dstBinding = 6;
    writes[6].descriptorCount = 1;
    writes[6].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[6].pImageInfo = &terrainWeightImageInfo;

    writes[7].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[7].dstSet = storedBatch.gpuComputeSet;
    writes[7].dstBinding = 7;
    writes[7].descriptorCount = 1;
    writes[7].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[7].pImageInfo = &densityMapImageInfo;

    writes[8].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[8].dstSet = storedBatch.gpuComputeSet;
    writes[8].dstBinding = 8;
    writes[8].descriptorCount = 1;
    writes[8].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[8].pImageInfo = &inclusionMaskImageInfo;

    writes[9].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[9].dstSet = storedBatch.gpuComputeSet;
    writes[9].dstBinding = 9;
    writes[9].descriptorCount = 1;
    writes[9].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[9].pImageInfo = &exclusionMaskImageInfo;

    vkUpdateDescriptorSets(m_impl->device.Device(), 10u, writes, 0u, nullptr);
}

void Renderer::SubmitFoliageHismDraw(const FoliageHismDrawDesc& draw)
{
    GEN_ASSERT(m_isInitialized, "Renderer not initialized");

    if (!m_impl->bindlessReady)
    {
        return;
    }

    if (draw.indexCount == 0 || draw.instances.IsEmpty())
    {
        return;
    }

    BindlessMeshResidentDesc residentMesh{};
    residentMesh.meshKey = draw.meshKey;
    residentMesh.sharedIndexBufferKey = draw.sharedIndexBufferKey;
    residentMesh.vertexData = draw.vertexData;
    residentMesh.indexData = draw.indexData;
    residentMesh.vertexStride = draw.vertexStride;
    residentMesh.indexElementSize = draw.indexElementSize;

    u32 cacheIndex = kInvalidIndex;
    if (!m_impl->EnsureSceneMeshResident(residentMesh, cacheIndex))
    {
        return;
    }

    if (cacheIndex < m_impl->sceneMeshCacheCount)
    {
        const auto& entry = m_impl->sceneMeshCache[cacheIndex];
        if (entry.valid && entry.vertexStride != kBindlessVertexStride)
        {
            static_cast<void>(EnsureBindlessStridePipeline(entry.vertexStride));
            static_cast<void>(EnsureBindlessRefractionStridePipeline(entry.vertexStride));
            static_cast<void>(EnsureBindlessTransparentStridePipeline(entry.vertexStride));
            static_cast<void>(EnsureGBufferStridePipeline(entry.vertexStride));
            static_cast<void>(EnsureShadowStridePipeline(entry.vertexStride));
            static_cast<void>(EnsureSelectionIdStridePipeline(entry.vertexStride));
            static_cast<void>(EnsureSelectionMaskStridePipeline(entry.vertexStride));
        }
    }

    const u64 batchKey = (draw.batchKey != 0ull)
        ? draw.batchKey
        : (draw.meshKey ^ (static_cast<u64>(draw.firstIndex) << 32ull) ^ static_cast<u64>(draw.indexCount));
    Impl::GrassRenderBatch& storedBatch = m_impl->foliageHismBatchCache[batchKey];

    const u64 previousResolvedStateRevision = storedBatch.resolvedStateRevision;
    const u32 previousInstanceCount = storedBatch.instanceCount;
    const VkBuffer previousInstanceBuffer = storedBatch.instanceBuffer.buffer;

    storedBatch.batchKey = batchKey;
    storedBatch.meshHandle = draw.meshHandle;
    storedBatch.materialHandle = draw.materialHandle;
    storedBatch.shaderHandle = draw.shaderHandle;
    const u32 submittedInstanceCount = static_cast<u32>(draw.instances.Size());
    storedBatch.instanceCount = submittedInstanceCount;
    storedBatch.indexCount = draw.indexCount;
    storedBatch.firstIndex = draw.firstIndex;
    storedBatch.vertexOffset = draw.vertexOffset;
    storedBatch.castShadows = draw.castShadows;
    storedBatch.meshCacheIndex = cacheIndex;
    storedBatch.grassRenderEnabled = draw.grassRenderEnabled;
    storedBatch.debugDisableWind = draw.debugDisableWind;
    storedBatch.debugForceSimpleWind = draw.debugForceSimpleWind;

    storedBatch.templateDraw = {};
    storedBatch.templateDraw.meshCacheIndex = cacheIndex;
    storedBatch.templateDraw.indexOffset = draw.firstIndex;
    storedBatch.templateDraw.indexCount = draw.indexCount;
    storedBatch.templateDraw.castShadows = draw.castShadows;
    storedBatch.templateDraw.isFoliage = true;
    storedBatch.templateDraw.textureIndex = draw.textureIndex;
    storedBatch.templateDraw.baseColor = draw.baseColor;
    storedBatch.templateDraw.materialType = static_cast<u32>(draw.materialType);
    storedBatch.templateDraw.roughness = draw.roughness;
    storedBatch.templateDraw.specular = draw.specular;
    storedBatch.templateDraw.metallic = draw.metallic;
    storedBatch.templateDraw.twoSided = draw.twoSided;
    storedBatch.templateDraw.alphaType = static_cast<u32>(draw.alphaType);
    storedBatch.templateDraw.alphaCutoff = draw.alphaCutoff;
    storedBatch.templateDraw.uvType = static_cast<u32>(draw.uvType);
    storedBatch.templateDraw.uvTiling = draw.uvTiling;
    storedBatch.templateDraw.uvOffset = draw.uvOffset;
    storedBatch.templateDraw.uvScrollSpeed = draw.uvScrollSpeed;
    storedBatch.templateDraw.uvRotationSpeed = draw.uvRotationSpeed;
    storedBatch.templateDraw.emissiveColor = draw.emissiveColor;
    storedBatch.templateDraw.emissiveIntensity = draw.emissiveIntensity;
    storedBatch.templateDraw.emissiveTextureIndex = draw.emissiveTextureIndex;
    storedBatch.templateDraw.windEnabled = draw.windEnabled;
    storedBatch.templateDraw.windDistributionType = static_cast<u32>(draw.windDistributionType);
    storedBatch.templateDraw.windAmplitude = draw.windAmplitude;
    storedBatch.templateDraw.windFrequency = draw.windFrequency;
    storedBatch.templateDraw.windStiffness = draw.windStiffness;
    storedBatch.templateDraw.windGustStrength = draw.windGustStrength;
    storedBatch.templateDraw.foliageGradientEnabled = draw.foliageGradientEnabled;
    storedBatch.templateDraw.foliageRootColor = draw.foliageRootColor;
    storedBatch.templateDraw.foliageTipColor = draw.foliageTipColor;
    storedBatch.templateDraw.foliageGradientStrength = draw.foliageGradientStrength;
    storedBatch.templateDraw.foliageAlbedoInfluence = draw.foliageAlbedoInfluence;
    storedBatch.templateDraw.grassRenderEnabled = draw.grassRenderEnabled;
    storedBatch.templateDraw.grassShaderAssetHigh = draw.grassShaderAssetHigh;
    storedBatch.templateDraw.grassShaderAssetLow = draw.grassShaderAssetLow;
    storedBatch.templateDraw.grassFloatCount = std::min(draw.grassFloatCount, BindlessMeshDrawDesc::kMaxGrassFloatParameters);
    std::memcpy(storedBatch.templateDraw.grassFloatValues, draw.grassFloatValues, sizeof(storedBatch.templateDraw.grassFloatValues));
    storedBatch.templateDraw.grassVectorCount = std::min(draw.grassVectorCount, BindlessMeshDrawDesc::kMaxGrassVectorParameters);
    std::memcpy(storedBatch.templateDraw.grassVectorValues, draw.grassVectorValues, sizeof(storedBatch.templateDraw.grassVectorValues));
    storedBatch.templateDraw.grassTextureCount = std::min(draw.grassTextureCount, BindlessMeshDrawDesc::kMaxGrassTextureParameters);
    std::memcpy(storedBatch.templateDraw.grassTextureIndices, draw.grassTextureIndices, sizeof(storedBatch.templateDraw.grassTextureIndices));

    const u64 resolvedStateRevision = BuildGrassResolvedStateRevision(draw, cacheIndex);
    if (resolvedStateRevision != previousResolvedStateRevision)
    {
        storedBatch.resolvedStateRevision = resolvedStateRevision;
        storedBatch.resolvedStateDirty = true;
        m_impl->submittedGrassBatchSortDirty = true;
    }

    const VkDeviceSize requiredInstanceBytes = sizeof(Mat4x4) * static_cast<VkDeviceSize>(submittedInstanceCount);
    const bool uploadChangedInstances =
        storedBatch.uploadRevision != draw.uploadRevision
        || storedBatch.instanceBuffer.buffer == VK_NULL_HANDLE
        || storedBatch.instanceBuffer.size < requiredInstanceBytes;
    if (requiredInstanceBytes > 0 && uploadChangedInstances)
    {
        ZoneScopedN("HISMInstanceBufferUpload");
        storedBatch.instances.assign(draw.instances.begin(), draw.instances.end());

        if (storedBatch.instanceBuffer.buffer == VK_NULL_HANDLE || storedBatch.instanceBuffer.size < requiredInstanceBytes)
        {
            if (storedBatch.instanceBuffer.buffer != VK_NULL_HANDLE)
            {
                m_impl->RetireBuffer(m_currentFrame, storedBatch.instanceBuffer);
            }

            VkDeviceSize newCapacityBytes = storedBatch.instanceBuffer.size;
            if (newCapacityBytes == 0)
            {
                newCapacityBytes = sizeof(Mat4x4) * 256ull;
            }
            while (newCapacityBytes < requiredInstanceBytes)
            {
                newCapacityBytes *= 2ull;
            }

            storedBatch.instanceBuffer = m_impl->memory.CreateBuffer(
                newCapacityBytes,
                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                MemoryLocation::HostCoherent);
        }

        if (storedBatch.instanceBuffer.mappedData != nullptr)
        {
            std::memcpy(
                storedBatch.instanceBuffer.mappedData,
                storedBatch.instances.data(),
                static_cast<size_t>(requiredInstanceBytes));
        }

        storedBatch.resolvedStateDirty = true;
    }

    storedBatch.uploadRevision = draw.uploadRevision;

    if (storedBatch.submittedFrameId != m_impl->beginFrameAccepted)
    {
        storedBatch.submittedFrameId = m_impl->beginFrameAccepted;
        m_impl->submittedFoliageHismBatchKeys.push_back(batchKey);
        m_impl->submittedGrassBatchSortDirty = true;
    }

    if (storedBatch.instanceCount != previousInstanceCount
        || storedBatch.instanceBuffer.buffer != previousInstanceBuffer)
    {
        storedBatch.resolvedStateDirty = true;
        m_impl->submittedGrassBatchSortDirty = true;
    }
}

void Renderer::DrawSubmittedFoliageBatches()
{
    GEN_ASSERT(m_isInitialized, "Renderer not initialized");
    ZoneScopedN("DrawSubmittedFoliageBatches");

    if (!m_impl->bindlessReady || m_impl->foliageDrawCount < 2u)
    {
        return;
    }

    std::stable_sort(
        m_impl->foliageDrawQueue,
        m_impl->foliageDrawQueue + m_impl->foliageDrawCount,
        [](const Impl::SceneDrawItem& a, const Impl::SceneDrawItem& b)
        {
            if (a.transparentSortDistanceSq != b.transparentSortDistanceSq)
            {
                return a.transparentSortDistanceSq > b.transparentSortDistanceSq;
            }
            if (a.meshCacheIndex != b.meshCacheIndex)
            {
                return a.meshCacheIndex < b.meshCacheIndex;
            }
            if (a.indexOffset != b.indexOffset)
            {
                return a.indexOffset < b.indexOffset;
            }
            if (a.indexCount != b.indexCount)
            {
                return a.indexCount < b.indexCount;
            }
            return a.materialType < b.materialType;
        });
}

void Renderer::DrawSubmittedGrassBatches()
{
    GEN_ASSERT(m_isInitialized, "Renderer not initialized");
    ZoneScopedN("DrawSubmittedGrassBatches");

    if (!m_impl->bindlessReady || m_impl->submittedFoliageHismBatchKeys.empty())
    {
        m_impl->lastFrameProceduralGrassGpuDebugStats = {};
        return;
    }

    if (m_impl->grassBatchesPrepared)
    {
        return;
    }

    m_impl->submittedGrassBatchList.clear();
    m_impl->submittedGrassBatchList.reserve(m_impl->submittedFoliageHismBatchKeys.size());

    const auto hasLiveSubmissionPayload = [](const Impl::GrassRenderBatch& batch) -> bool
    {
        return HasLiveGrassSubmissionPayload(batch);
    };

    u64 submittedOrderHash = 1469598103934665603ull;
    bool hasDirtyResolvedState = false;
    for (u64 batchKey : m_impl->submittedFoliageHismBatchKeys)
    {
        const auto batchIt = m_impl->foliageHismBatchCache.find(batchKey);
        if (batchIt == m_impl->foliageHismBatchCache.end())
        {
            continue;
        }

        Impl::GrassRenderBatch& batch = batchIt->second;
        if (!hasLiveSubmissionPayload(batch))
        {
            continue;
        }

        m_impl->submittedGrassBatchList.push_back(&batch);
        HashAppendValue(submittedOrderHash, batch.batchKey);
        hasDirtyResolvedState = hasDirtyResolvedState || batch.resolvedStateDirty;
    }

    if (m_impl->submittedGrassBatchList.empty())
    {
        m_impl->lastFrameProceduralGrassGpuDebugStats = {};
        return;
    }

    ProceduralGrassGpuDebugStats proceduralGpuStats{};
    for (Impl::GrassRenderBatch* batch : m_impl->submittedGrassBatchList)
    {
        if (batch == nullptr || !batch->gpuProcedural)
        {
            continue;
        }

        ++proceduralGpuStats.gpuBatchCount;
        ++proceduralGpuStats.computeDispatchCount;
        proceduralGpuStats.candidateRenderChunkCount += static_cast<u32>(batch->gpuPayload.dispatchChunks.size());
        proceduralGpuStats.maxInstanceCapacity += std::max(batch->gpuPayload.maxGeneratedInstances, 1u);
        proceduralGpuStats.totalReservedInstanceBudget += std::max(batch->gpuPayload.maxGeneratedInstances, 1u);
        proceduralGpuStats.jitterStrengthGpu = batch->gpuPayload.type.jitterStrength;
        proceduralGpuStats.cellRandomOffsetStrengthGpu = batch->gpuPayload.type.cellRandomOffsetStrength;
        proceduralGpuStats.cellRotationRangeGpu = batch->gpuPayload.type.cellRotationRangeDegrees;
        proceduralGpuStats.windEnabledGpu = batch->templateDraw.windEnabled ? 1u : 0u;
        proceduralGpuStats.windAmplitudeGpu = batch->templateDraw.windAmplitude;
        proceduralGpuStats.windFrequencyGpu = batch->templateDraw.windFrequency;
        proceduralGpuStats.windStiffnessGpu = batch->templateDraw.windStiffness;
        proceduralGpuStats.windGustStrengthGpu = batch->templateDraw.windGustStrength;

        if (batch->gpuCounterBuffer.mappedData != nullptr)
        {
            const auto* counter = static_cast<const ProceduralGrassComputeCounterGPU*>(batch->gpuCounterBuffer.mappedData);
            batch->gpuAcceptedCount = counter->acceptedInstanceCount;
            batch->gpuGeneratedCount = counter->generatedInstanceCount;
            batch->gpuDroppedCount = counter->droppedCount;
            proceduralGpuStats.candidateCount += counter->candidateCount;
            proceduralGpuStats.acceptedInstanceCount += counter->acceptedInstanceCount;
            proceduralGpuStats.generatedInstanceCount += counter->generatedInstanceCount;
            proceduralGpuStats.droppedInstanceCount += counter->droppedCount;
            proceduralGpuStats.bufferOverflowFlag |= counter->bufferOverflowFlag;
            proceduralGpuStats.counterOverflowFlag |= counter->counterOverflowFlag;
            proceduralGpuStats.rejectOutOfBoundsCount += counter->rejectOutOfBoundsCount;
            proceduralGpuStats.rejectInclusionCount += counter->rejectInclusionCount;
            proceduralGpuStats.rejectExclusionCount += counter->rejectExclusionCount;
            proceduralGpuStats.rejectLayerCount += counter->rejectLayerCount;
            proceduralGpuStats.rejectPatchCount += counter->rejectPatchCount;
            proceduralGpuStats.rejectHeightCount += counter->rejectHeightCount;
            proceduralGpuStats.rejectSlopeCount += counter->rejectSlopeCount;
            proceduralGpuStats.rejectDensityCount += counter->rejectDensityCount;

            const auto* chunkCounters = reinterpret_cast<const ProceduralGrassComputeChunkCounterGPU*>(counter + 1);
            for (u32 chunkIndex = 0u; chunkIndex < counter->chunkCount; ++chunkIndex)
            {
                proceduralGpuStats.droppedInstancesPerChunk.push_back(chunkCounters[chunkIndex].droppedCount);
            }
        }

        if (batch->gpuIndirectBuffer.mappedData != nullptr)
        {
            const auto* indirect = static_cast<const VkDrawIndexedIndirectCommand*>(batch->gpuIndirectBuffer.mappedData);
            const u32 drawCount = std::max(batch->gpuIndirectDrawCount, 1u);
            proceduralGpuStats.activeIndirectDrawCount += batch->gpuIndirectDrawCount;
            for (u32 drawIndex = 0u; drawIndex < drawCount; ++drawIndex)
            {
                proceduralGpuStats.indirectInstanceCount += indirect[drawIndex].instanceCount;
            }
        }
    }
    m_impl->lastFrameProceduralGrassGpuDebugStats = proceduralGpuStats;

    const bool submittedOrderChanged =
        submittedOrderHash != m_impl->submittedGrassBatchOrderHash
        || static_cast<u32>(m_impl->submittedGrassBatchList.size()) != m_impl->submittedGrassBatchCountSnapshot;
    if (submittedOrderChanged)
    {
        m_impl->submittedGrassBatchOrderHash = submittedOrderHash;
        m_impl->submittedGrassBatchCountSnapshot = static_cast<u32>(m_impl->submittedGrassBatchList.size());
        m_impl->submittedGrassBatchSortDirty = true;
    }

    auto resolveBatchState = [this](Impl::GrassRenderBatch& batch)
    {
        if (batch.meshCacheIndex >= m_impl->sceneMeshCacheCount)
        {
            batch.resolvedState = {};
            batch.resolvedStateDirty = false;
            return;
        }

        const auto& mesh = m_impl->sceneMeshCache[batch.meshCacheIndex];
        if (!mesh.valid)
        {
            batch.resolvedState = {};
            batch.resolvedStateDirty = false;
            return;
        }

        const CachedPipeline* mainPipeline    = &m_impl->bindlessPipeline;
        const CachedPipeline* shadowPipeline  = &m_impl->shadowPipeline;
        const CachedPipeline* gbufferPipeline = &m_impl->gbufferPipeline;

        // Prefer the dedicated grass instance-buffer pipelines when available.
        // These read the model matrix from vertex binding 1 (per-instance, stride=64)
        // so only one SSBO entry per batch is needed instead of one per instance.
        if (m_impl->grassBindlessPipeline.pipeline != VK_NULL_HANDLE)
        {
            mainPipeline = &m_impl->grassBindlessPipeline;
        }
        if (m_impl->grassGbufferPipeline.pipeline != VK_NULL_HANDLE)
        {
            gbufferPipeline = &m_impl->grassGbufferPipeline;
        }
        if (m_impl->grassShadowPipeline.pipeline != VK_NULL_HANDLE)
        {
            shadowPipeline = &m_impl->grassShadowPipeline;
        }

        auto findGrassStridePipeline = [](Impl::StridePipelineEntry* entries,
                                          u32 count,
                                          u32 vertexStride) -> const CachedPipeline*
        {
            for (u32 i = 0; i < count; ++i)
            {
                const Impl::StridePipelineEntry& entry = entries[i];
                if (entry.valid && entry.vertexStride == vertexStride)
                {
                    return &entry.pipeline;
                }
            }

            return nullptr;
        };

        auto createGrassStridePipeline = [this, &findGrassStridePipeline](Impl::StridePipelineEntry* entries,
                                                                          u32& count,
                                                                          u32 vertexStride,
                                                                          const GraphicsPipelineDesc& desc,
                                                                          const char* label) -> const CachedPipeline*
        {
            if (vertexStride == 0u || vertexStride == kBindlessVertexStride)
            {
                return nullptr;
            }

            if (const CachedPipeline* existing = findGrassStridePipeline(entries, count, vertexStride))
            {
                return existing;
            }

            if (count >= kMaxStridePipelineVariants)
            {
                GEN_LOG_WARN(
                    Core::Log::Category::Renderer,
                    "%s grass stride pipeline cache full (%u variants)",
                    label,
                    kMaxStridePipelineVariants);
                return nullptr;
            }

            GraphicsPipelineDesc strideDesc = desc;
            strideDesc.vertexBindingStride = vertexStride;
            strideDesc.instanceVertexBindingStride = sizeof(Mat4x4);
            strideDesc.instanceVertexFirstLocation = 4u;
            strideDesc.overridePipelineLayout = m_impl->bindless.PipelineLayout();

            CachedPipeline pipeline = m_impl->pipeline.CreateGraphicsPipeline(strideDesc);
            if (pipeline.pipeline == VK_NULL_HANDLE)
            {
                GEN_LOG_WARN(
                    Core::Log::Category::Renderer,
                    "Failed to create %s grass instance-buffer pipeline variant for stride %u",
                    label,
                    vertexStride);
                return nullptr;
            }

            Impl::StridePipelineEntry& slot = entries[count++];
            slot.vertexStride = vertexStride;
            slot.pipeline = pipeline;
            slot.valid = true;
            return &slot.pipeline;
        };

        if (mesh.vertexStride != kBindlessVertexStride)
        {
            GraphicsPipelineDesc grassMainDesc{};
            grassMainDesc.vertexShader = &m_impl->grassBindlessVert;
            grassMainDesc.fragmentShader = &m_impl->bindlessFrag;
            grassMainDesc.topology = PrimitiveTopology::TriangleList;
            grassMainDesc.raster.cullMode = CullMode::None;
            grassMainDesc.raster.frontFace = FrontFace::CounterClockwise;
            grassMainDesc.depthStencil.depthTestEnable = true;
            grassMainDesc.depthStencil.depthWriteEnable = true;
            grassMainDesc.depthStencil.depthCompareOp = CompareOp::GreaterOrEqual;
            grassMainDesc.blend.blendEnable = false;
            grassMainDesc.colorFormat = kSceneHdrFormat;
            grassMainDesc.depthFormat = VK_FORMAT_D32_SFLOAT;

            if (m_impl->grassBindlessVert.module != VK_NULL_HANDLE)
            {
                if (const CachedPipeline* pipeline = createGrassStridePipeline(
                        m_impl->grassBindlessStridePipelines,
                        m_impl->grassBindlessStridePipelineCount,
                        mesh.vertexStride,
                        grassMainDesc,
                        "main"))
                {
                    mainPipeline = pipeline;
                }
            }

            GraphicsPipelineDesc grassShadowDesc{};
            grassShadowDesc.vertexShader = &m_impl->grassShadowVert;
            grassShadowDesc.fragmentShader = &m_impl->shadowFrag;
            grassShadowDesc.colorFormat = VK_FORMAT_UNDEFINED;
            grassShadowDesc.depthFormat = VK_FORMAT_D32_SFLOAT;
            grassShadowDesc.raster.cullMode = CullMode::Front;
            grassShadowDesc.raster.depthBias = true;
            grassShadowDesc.depthStencil.depthTestEnable = true;
            grassShadowDesc.depthStencil.depthWriteEnable = true;
            grassShadowDesc.depthStencil.depthCompareOp = CompareOp::LessOrEqual;

            if (m_impl->grassShadowVert.module != VK_NULL_HANDLE)
            {
                if (const CachedPipeline* pipeline = createGrassStridePipeline(
                        m_impl->grassShadowStridePipelines,
                        m_impl->grassShadowStridePipelineCount,
                        mesh.vertexStride,
                        grassShadowDesc,
                        "shadow"))
                {
                    shadowPipeline = pipeline;
                }
            }

            GraphicsPipelineDesc grassGbufferDesc = grassMainDesc;
            grassGbufferDesc.fragmentShader = &m_impl->gbufferFrag;
            grassGbufferDesc.colorAttachmentCount = 6;
            grassGbufferDesc.colorFormats[0] = VK_FORMAT_R8G8B8A8_UNORM;
            grassGbufferDesc.colorFormats[1] = VK_FORMAT_R8G8B8A8_UNORM;
            grassGbufferDesc.colorFormats[2] = VK_FORMAT_R8_UNORM;
            grassGbufferDesc.colorFormats[3] = VK_FORMAT_R8_UNORM;
            grassGbufferDesc.colorFormats[4] = VK_FORMAT_R8G8B8A8_UNORM;
            grassGbufferDesc.colorFormats[5] = VK_FORMAT_R8G8_UNORM;
            grassGbufferDesc.depthFormat = VK_FORMAT_D32_SFLOAT;
            grassGbufferDesc.sampleCount = m_impl->gbufferSampleCount;

            if (m_impl->grassBindlessVert.module != VK_NULL_HANDLE)
            {
                if (const CachedPipeline* pipeline = createGrassStridePipeline(
                        m_impl->grassGbufferStridePipelines,
                        m_impl->grassGbufferStridePipelineCount,
                        mesh.vertexStride,
                        grassGbufferDesc,
                        "gbuffer"))
                {
                    gbufferPipeline = pipeline;
                }
            }
        }

        batch.resolvedState.pipeline = mainPipeline->pipeline;
        batch.resolvedState.shadowPipeline = shadowPipeline->pipeline;
        batch.resolvedState.gbufferPipeline = gbufferPipeline->pipeline;
        batch.resolvedState.pipelineLayout = m_impl->bindless.PipelineLayout();
        batch.resolvedState.vertexBuffer = mesh.vertexBuffer.buffer;
        batch.resolvedState.indexBuffer = mesh.indexBuffer.buffer;
        batch.resolvedState.instanceBuffer = batch.instanceBuffer.buffer;
        batch.resolvedState.vertexOffset = 0;
        batch.resolvedState.instanceOffset = 0;
        batch.resolvedState.indexCount = batch.indexCount;
        batch.resolvedState.instanceCount = batch.instanceCount;
        batch.resolvedState.firstIndex = batch.firstIndex;
        batch.resolvedState.vertexOffsetIndex = batch.vertexOffset;
        batch.resolvedState.lod = 0u;
        batch.resolvedStateDirty = false;
    };

    const bool needsResolveOrSort = m_impl->submittedGrassBatchSortDirty || hasDirtyResolvedState;
    for (Impl::GrassRenderBatch* batch : m_impl->submittedGrassBatchList)
    {
        if (batch == nullptr)
        {
            continue;
        }

        batch->resolvedState.materialDescriptorSet = m_impl->bindless.Set0();
        batch->resolvedState.bindlessDescriptorSet = m_impl->bindless.Set1(m_currentFrame);

        if (needsResolveOrSort || batch->resolvedStateDirty)
        {
            resolveBatchState(*batch);
        }
    }

    if (m_impl->submittedGrassBatchSortDirty && m_impl->submittedGrassBatchList.size() > 1u)
    {
        std::stable_sort(
            m_impl->submittedGrassBatchList.begin(),
            m_impl->submittedGrassBatchList.end(),
            [](const Impl::GrassRenderBatch* lhs, const Impl::GrassRenderBatch* rhs)
            {
                if (lhs == nullptr || rhs == nullptr)
                {
                    return lhs != nullptr;
                }

                const auto& a = lhs->resolvedState;
                const auto& b = rhs->resolvedState;
                if (a.pipeline != b.pipeline)
                {
                    return a.pipeline < b.pipeline;
                }
                if (a.materialDescriptorSet != b.materialDescriptorSet)
                {
                    return a.materialDescriptorSet < b.materialDescriptorSet;
                }
                if (a.vertexBuffer != b.vertexBuffer)
                {
                    return a.vertexBuffer < b.vertexBuffer;
                }
                if (a.lod != b.lod)
                {
                    return a.lod < b.lod;
                }
                if (lhs->materialHandle != rhs->materialHandle)
                {
                    return lhs->materialHandle < rhs->materialHandle;
                }
                return lhs->batchKey < rhs->batchKey;
            });
    }
    m_impl->submittedGrassBatchSortDirty = false;

    static thread_local std::vector<GpuTransform> s_grassTransforms{};
    static thread_local std::vector<GpuMaterial> s_grassMaterials{};
    static thread_local std::vector<GpuDrawParameters> s_grassDrawParameters{};

    // ── Count non-empty batches for SSBO reservation ────────────────────────
    // With the instance-buffer grass path one SSBO entry is written per BATCH
    // (not per instance), so dense grass fields no longer exhaust the shared
    // kMaxSceneDrawsPerFrame record budget.

    u32 totalGrassBatches = 0u;
    for (const Impl::GrassRenderBatch* batch : m_impl->submittedGrassBatchList)
    {
        if (batch != nullptr && hasLiveSubmissionPayload(*batch))
        {
            ++totalGrassBatches;
        }
    }

    if (totalGrassBatches == 0u)
    {
        return;
    }

    const u32 reservedGenericRecords = std::min(
        kMaxSceneDrawsPerFrame,
        m_impl->sceneDrawCount + m_impl->foliageDrawCount);
    const u32 availableGrassRecords = kMaxSceneDrawsPerFrame - reservedGenericRecords;

    if (totalGrassBatches > availableGrassRecords)
    {
        GEN_LOG_WARN(
            Core::Log::Category::Renderer,
            "Grass batch records exceed remaining frame draw capacity (%u batches vs %u available); clamping",
            totalGrassBatches,
            availableGrassRecords);
        totalGrassBatches = availableGrassRecords;
    }

    if (totalGrassBatches == 0u)
    {
        return;
    }

    const u32 grassRecordBaseIndex = kMaxSceneDrawsPerFrame - totalGrassBatches;

    s_grassTransforms.resize(totalGrassBatches);
    s_grassMaterials.resize(totalGrassBatches);
    s_grassDrawParameters.resize(totalGrassBatches);

    const bool taaModeActive = IsTaaMode(m_impl->postProcessSettings.antiAliasingMode) &&
        m_impl->offscreenEnabled &&
        m_impl->viewportWidth > 0 &&
        m_impl->viewportHeight > 0;

    const Mat4x4 baseViewProj = Mat4x4(m_impl->projMatrix * m_impl->viewMatrix);
    Mat4x4 rasterProj = m_impl->projMatrix;
    Mat4x4 rasterViewProj = baseViewProj;

    if (taaModeActive)
    {
        const u32 taaPhase = static_cast<u32>((m_impl->beginFrameAccepted % 8ull) + 1ull);
        const f32 haltonX = HaltonSequence(taaPhase, 2u) - 0.5f;
        const f32 haltonY = HaltonSequence(taaPhase, 3u) - 0.5f;

        const f32 currJitterNdcX = (2.0f * haltonX * kTaaJitterScale) / static_cast<f32>(m_impl->viewportWidth);
        const f32 currJitterNdcY = (2.0f * haltonY * kTaaJitterScale) / static_cast<f32>(m_impl->viewportHeight);
        rasterProj = BuildJitteredProjection(m_impl->projMatrix, currJitterNdcX, currJitterNdcY);
        rasterViewProj = Mat4x4(rasterProj * m_impl->viewMatrix);
    }

    const auto uvNow = std::chrono::steady_clock::now();
    const f32 uvTimeSeconds = static_cast<f32>(
        std::chrono::duration<double>(uvNow - m_impl->statsStartTime).count());

    if (!m_impl->windTimeInitialized)
    {
        m_impl->windLastUpdateTime = uvNow;
        m_impl->windTimeInitialized = true;
    }
    const f32 windDeltaTime = std::max(
        0.0f,
        static_cast<f32>(std::chrono::duration<double>(uvNow - m_impl->windLastUpdateTime).count()));
    m_impl->windLastUpdateTime = uvNow;
    if (m_impl->windSettings.enabled && !m_impl->windSettings.freezeTime)
    {
        m_impl->windTimeSeconds += windDeltaTime;
    }

    // Column-major identity matrix written into GpuTransform.model for grass batch entries.
    static constexpr f32 kIdentityMatrix[16] = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };

    u32 batchDrawIndex = 0u;
    {
        ZoneScopedN("GrassDrawCalls");
        for (Impl::GrassRenderBatch* batch : m_impl->submittedGrassBatchList)
        {
            if (batch == nullptr || !hasLiveSubmissionPayload(*batch))
            {
                continue;
            }

            if (batchDrawIndex >= totalGrassBatches)
            {
                break;
            }

            // One SSBO slot per batch.  The grass vertex shader reads the
            // view-projection from transforms[batchIndex].mvp and per-instance
            // model matrices from vertex binding 1.
            batch->firstDrawIndex = grassRecordBaseIndex + batchDrawIndex;

            const auto& draw = batch->templateDraw;

            // ── GpuTransform: store viewProj in .mvp; wind globals in remaining fields ─
            std::memcpy(s_grassTransforms[batchDrawIndex].mvp,   rasterViewProj.Data(), 64);
            std::memcpy(s_grassTransforms[batchDrawIndex].model, kIdentityMatrix,        64);
            s_grassTransforms[batchDrawIndex].skinning[0] = 0u;
            s_grassTransforms[batchDrawIndex].skinning[1] = 0u;
            s_grassTransforms[batchDrawIndex].skinning[2] = 0u;
            s_grassTransforms[batchDrawIndex].skinning[3] = 0u;
            // Grass shaders derive stable per-instance variation from the instance matrix.
            s_grassTransforms[batchDrawIndex].windPhase     = batch->debugForceSimpleWind ? -1.0f : 0.0f;
            s_grassTransforms[batchDrawIndex].windStrength  = 1.0f;
            s_grassTransforms[batchDrawIndex].windDirOffset = 0.0f;
            s_grassTransforms[batchDrawIndex].windPad0      = 0.0f;
            s_grassTransforms[batchDrawIndex].windTime          = m_impl->windTimeSeconds;
            s_grassTransforms[batchDrawIndex].windSpeed         = m_impl->windSettings.speed;
            s_grassTransforms[batchDrawIndex].windGlobalStrength = m_impl->windSettings.strength;
            s_grassTransforms[batchDrawIndex].windEnabled       =
                (m_impl->windSettings.enabled && !batch->debugDisableWind) ? 1.0f : 0.0f;
            s_grassTransforms[batchDrawIndex].windDirection[0]  = m_impl->windSettings.direction.x;
            s_grassTransforms[batchDrawIndex].windDirection[1]  = m_impl->windSettings.direction.y;
            s_grassTransforms[batchDrawIndex].windPad1[0]       = 0.0f;
            s_grassTransforms[batchDrawIndex].windPad1[1]       = 0.0f;

            // ── GpuMaterial ──────────────────────────────────────────────────
            auto& material = s_grassMaterials[batchDrawIndex];
            material.textureIndex = draw.textureIndex;
            material.materialType = draw.materialType;
            material.alphaType    = draw.alphaType;
            material.materialFlags = (draw.twoSided || draw.grassRenderEnabled) ? 1u : 0u;
            material.baseColor[0] = draw.baseColor.x;
            material.baseColor[1] = draw.baseColor.y;
            material.baseColor[2] = draw.baseColor.z;
            material.baseColor[3] = draw.baseColor.w;
            material.roughness    = draw.roughness;
            material.specular     = draw.specular;
            material.metallic     = draw.metallic;
            material.alphaCutoff  = draw.alphaCutoff;
            material.uvType       = draw.uvType;
            material.pad1         = 0u;
            material.uvTiling[0]  = draw.uvTiling.x;
            material.uvTiling[1]  = draw.uvTiling.y;
            material.uvOffset[0]  = draw.uvOffset.x + draw.uvScrollSpeed.x * uvTimeSeconds;
            material.uvOffset[1]  = draw.uvOffset.y + draw.uvScrollSpeed.y * uvTimeSeconds;
            material.uvScrollSpeed[0]  = draw.uvScrollSpeed.x;
            material.uvScrollSpeed[1]  = draw.uvScrollSpeed.y;
            material.uvRotationSpeed   = draw.uvRotationSpeed * uvTimeSeconds;
            material.windAmplitude     = draw.windAmplitude;
            material.windFrequency     = draw.windFrequency;
            material.windStiffness     = draw.windStiffness;
            material.emissiveColor[0]  = draw.emissiveColor.x;
            material.emissiveColor[1]  = draw.emissiveColor.y;
            material.emissiveColor[2]  = draw.emissiveColor.z;
            material.emissiveColor[3]  = draw.emissiveIntensity;
            material.emissiveTextureIndex   = draw.emissiveTextureIndex;
            material.windEnabled            = draw.windEnabled ? 1u : 0u;
            material.windDistributionType   = draw.windDistributionType;
            material.windGustStrength       = draw.windGustStrength;
            material.foliageGradientEnabled = draw.foliageGradientEnabled ? 1u : 0u;
            material.foliageAlbedoInfluence = std::clamp(draw.foliageAlbedoInfluence, 0.0f, 1.0f);
            material.foliageGradientPadding[0] = 0u;
            material.foliageGradientPadding[1] = 0u;
            material.foliageRootColor[0] = draw.foliageRootColor.x;
            material.foliageRootColor[1] = draw.foliageRootColor.y;
            material.foliageRootColor[2] = draw.foliageRootColor.z;
            material.foliageRootColor[3] = 1.0f;
            material.foliageTipColor[0] = draw.foliageTipColor.x;
            material.foliageTipColor[1] = draw.foliageTipColor.y;
            material.foliageTipColor[2] = draw.foliageTipColor.z;
            material.foliageTipColor[3] = 1.0f;
            material.foliageGradientStrength = std::clamp(draw.foliageGradientStrength, 0.0f, 1.0f);
            material.foliageGradientPad[0] = 0.0f;
            material.foliageGradientPad[1] = 0.0f;
            material.foliageGradientPad[2] = 0.0f;

            // ── GpuDrawParameters ────────────────────────────────────────────
            auto& drawParameters = s_grassDrawParameters[batchDrawIndex];
            drawParameters = {};
            drawParameters.materialIndex     = grassRecordBaseIndex + batchDrawIndex;
            drawParameters.selectionIndex    = 0u;
            drawParameters.grassRenderEnabled = draw.grassRenderEnabled ? 1u : 0u;
            if (draw.grassRenderEnabled)
            {
                drawParameters.grassShaderAssetHigh = draw.grassShaderAssetHigh;
                drawParameters.grassShaderAssetLow  = draw.grassShaderAssetLow;
                drawParameters.grassFloatCount   = std::min(draw.grassFloatCount, BindlessMeshDrawDesc::kMaxGrassFloatParameters);
                drawParameters.grassVectorCount  = std::min(draw.grassVectorCount, BindlessMeshDrawDesc::kMaxGrassVectorParameters);
                drawParameters.grassTextureCount = std::min(draw.grassTextureCount, BindlessMeshDrawDesc::kMaxGrassTextureParameters);
                std::memcpy(drawParameters.grassFloatValues,    draw.grassFloatValues,    sizeof(drawParameters.grassFloatValues));
                std::memcpy(drawParameters.grassTextureIndices, draw.grassTextureIndices, sizeof(drawParameters.grassTextureIndices));
                for (u32 vectorIndex = 0u; vectorIndex < BindlessMeshDrawDesc::kMaxGrassVectorParameters; ++vectorIndex)
                {
                    drawParameters.grassVectorValues[vectorIndex][0] = draw.grassVectorValues[vectorIndex].x;
                    drawParameters.grassVectorValues[vectorIndex][1] = draw.grassVectorValues[vectorIndex].y;
                    drawParameters.grassVectorValues[vectorIndex][2] = draw.grassVectorValues[vectorIndex].z;
                    drawParameters.grassVectorValues[vectorIndex][3] = draw.grassVectorValues[vectorIndex].w;
                }
            }

            // resolvedState instance count / geometry was already set by resolveBatchState;
            // keep it consistent with what SubmitFoliageHismDraw set.
            batch->resolvedState.instanceCount     = batch->instanceCount;
            batch->resolvedState.firstIndex        = batch->firstIndex;
            batch->resolvedState.indexCount        = batch->indexCount;
            batch->resolvedState.vertexOffsetIndex = batch->vertexOffset;

            ++batchDrawIndex;
        }
    }

    m_impl->bindless.UpdateTransformsRange(m_currentFrame, grassRecordBaseIndex, s_grassTransforms.data(), batchDrawIndex);
    m_impl->bindless.UpdateMaterialsRange(m_currentFrame, grassRecordBaseIndex, s_grassMaterials.data(), batchDrawIndex);
    m_impl->bindless.UpdateDrawParametersRange(m_currentFrame, grassRecordBaseIndex, s_grassDrawParameters.data(), batchDrawIndex);
    m_impl->grassBatchDrawRecordCount = batchDrawIndex;
    m_impl->grassBatchesPrepared = true;
}

void Renderer::DrawSubmittedBindlessMeshes()
{
    GEN_ASSERT(m_isInitialized, "Renderer not initialized");
    ZoneScoped;
    CPU_SCOPED_TIMER("DrawSubmittedBindlessMeshes");

    if (!m_impl->bindlessReady)
    {
        return;
    }

    DrawSubmittedFoliageBatches();
    DrawSubmittedGrassBatches();

    const u32 genericSubmittedCount = m_impl->sceneDrawCount;
    const u32 foliageSubmittedCount = m_impl->foliageDrawCount;

    if (m_impl->foliageDrawCount > 0u)
    {
        const u32 appendCount = std::min(
            kMaxSceneDrawsPerFrame - m_impl->sceneDrawCount,
            m_impl->foliageDrawCount);
        if (appendCount > 0u)
        {
            std::memcpy(
                m_impl->sceneDrawQueue + m_impl->sceneDrawCount,
                m_impl->foliageDrawQueue,
                sizeof(Impl::SceneDrawItem) * appendCount);
            m_impl->sceneDrawCount += appendCount;
        }
        m_impl->foliageDrawCount = 0u;
    }

    if (m_impl->grassDrawCount > 0u)
    {
        const u32 appendCount = std::min(
            kMaxSceneDrawsPerFrame - m_impl->sceneDrawCount,
            m_impl->grassDrawCount);
        if (appendCount > 0u)
        {
            std::memcpy(
                m_impl->sceneDrawQueue + m_impl->sceneDrawCount,
                m_impl->grassDrawQueue,
                sizeof(Impl::SceneDrawItem) * appendCount);
            m_impl->sceneDrawCount += appendCount;
        }
        m_impl->grassDrawCount = 0u;
    }

    BindlessMeshStats bindlessStats{};
    bindlessStats.totalSubmittedMeshItems = m_impl->sceneDrawCount + m_impl->grassBatchDrawRecordCount;
    bindlessStats.staticMeshItems = genericSubmittedCount;
    bindlessStats.foliageItems = 0u;
    bindlessStats.grassItems = m_impl->grassBatchDrawRecordCount;
    for (u32 drawIndex = 0u; drawIndex < m_impl->sceneDrawCount; ++drawIndex)
    {
        const Impl::SceneDrawItem& draw = m_impl->sceneDrawQueue[drawIndex];
        if (draw.useTerrainPipeline)
        {
            ++bindlessStats.terrainItems;
        }
        if (draw.isFoliage && !draw.grassRenderEnabled && drawIndex >= genericSubmittedCount)
        {
            ++bindlessStats.foliageItems;
        }
    }

    auto compareMaterialState = [](const Impl::SceneDrawItem& lhs, const Impl::SceneDrawItem& rhs)
    {
        if (lhs.useTerrainPipeline != rhs.useTerrainPipeline)
        {
            return lhs.useTerrainPipeline ? 1 : -1;
        }
        if (lhs.textureIndex != rhs.textureIndex)
        {
            return lhs.textureIndex < rhs.textureIndex ? -1 : 1;
        }
        if (lhs.baseColor.x != rhs.baseColor.x)
        {
            return PackFloatBits(lhs.baseColor.x) < PackFloatBits(rhs.baseColor.x) ? -1 : 1;
        }
        if (lhs.baseColor.y != rhs.baseColor.y)
        {
            return PackFloatBits(lhs.baseColor.y) < PackFloatBits(rhs.baseColor.y) ? -1 : 1;
        }
        if (lhs.baseColor.z != rhs.baseColor.z)
        {
            return PackFloatBits(lhs.baseColor.z) < PackFloatBits(rhs.baseColor.z) ? -1 : 1;
        }
        if (lhs.baseColor.w != rhs.baseColor.w)
        {
            return PackFloatBits(lhs.baseColor.w) < PackFloatBits(rhs.baseColor.w) ? -1 : 1;
        }
        if (lhs.materialType != rhs.materialType)
        {
            return lhs.materialType < rhs.materialType ? -1 : 1;
        }
        if (lhs.roughness != rhs.roughness)
        {
            return PackFloatBits(lhs.roughness) < PackFloatBits(rhs.roughness) ? -1 : 1;
        }
        if (lhs.specular != rhs.specular)
        {
            return PackFloatBits(lhs.specular) < PackFloatBits(rhs.specular) ? -1 : 1;
        }
        if (lhs.metallic != rhs.metallic)
        {
            return PackFloatBits(lhs.metallic) < PackFloatBits(rhs.metallic) ? -1 : 1;
        }
        if (lhs.twoSided != rhs.twoSided)
        {
            return lhs.twoSided ? 1 : -1;
        }
        if (lhs.alphaType != rhs.alphaType)
        {
            return lhs.alphaType < rhs.alphaType ? -1 : 1;
        }
        if (lhs.alphaCutoff != rhs.alphaCutoff)
        {
            return PackFloatBits(lhs.alphaCutoff) < PackFloatBits(rhs.alphaCutoff) ? -1 : 1;
        }
        if (lhs.uvType != rhs.uvType)
        {
            return lhs.uvType < rhs.uvType ? -1 : 1;
        }
        if (lhs.uvTiling.x != rhs.uvTiling.x)
        {
            return PackFloatBits(lhs.uvTiling.x) < PackFloatBits(rhs.uvTiling.x) ? -1 : 1;
        }
        if (lhs.uvTiling.y != rhs.uvTiling.y)
        {
            return PackFloatBits(lhs.uvTiling.y) < PackFloatBits(rhs.uvTiling.y) ? -1 : 1;
        }
        if (lhs.uvOffset.x != rhs.uvOffset.x)
        {
            return PackFloatBits(lhs.uvOffset.x) < PackFloatBits(rhs.uvOffset.x) ? -1 : 1;
        }
        if (lhs.uvOffset.y != rhs.uvOffset.y)
        {
            return PackFloatBits(lhs.uvOffset.y) < PackFloatBits(rhs.uvOffset.y) ? -1 : 1;
        }
        if (lhs.uvScrollSpeed.x != rhs.uvScrollSpeed.x)
        {
            return PackFloatBits(lhs.uvScrollSpeed.x) < PackFloatBits(rhs.uvScrollSpeed.x) ? -1 : 1;
        }
        if (lhs.uvScrollSpeed.y != rhs.uvScrollSpeed.y)
        {
            return PackFloatBits(lhs.uvScrollSpeed.y) < PackFloatBits(rhs.uvScrollSpeed.y) ? -1 : 1;
        }
        if (lhs.uvRotationSpeed != rhs.uvRotationSpeed)
        {
            return PackFloatBits(lhs.uvRotationSpeed) < PackFloatBits(rhs.uvRotationSpeed) ? -1 : 1;
        }
        if (lhs.emissiveColor.x != rhs.emissiveColor.x)
        {
            return PackFloatBits(lhs.emissiveColor.x) < PackFloatBits(rhs.emissiveColor.x) ? -1 : 1;
        }
        if (lhs.emissiveColor.y != rhs.emissiveColor.y)
        {
            return PackFloatBits(lhs.emissiveColor.y) < PackFloatBits(rhs.emissiveColor.y) ? -1 : 1;
        }
        if (lhs.emissiveColor.z != rhs.emissiveColor.z)
        {
            return PackFloatBits(lhs.emissiveColor.z) < PackFloatBits(rhs.emissiveColor.z) ? -1 : 1;
        }
        if (lhs.emissiveIntensity != rhs.emissiveIntensity)
        {
            return PackFloatBits(lhs.emissiveIntensity) < PackFloatBits(rhs.emissiveIntensity) ? -1 : 1;
        }
        if (lhs.emissiveTextureIndex != rhs.emissiveTextureIndex)
        {
            return lhs.emissiveTextureIndex < rhs.emissiveTextureIndex ? -1 : 1;
        }
        if (lhs.windEnabled != rhs.windEnabled)
        {
            return lhs.windEnabled ? 1 : -1;
        }
        if (lhs.windDistributionType != rhs.windDistributionType)
        {
            return lhs.windDistributionType < rhs.windDistributionType ? -1 : 1;
        }
        if (lhs.windAmplitude != rhs.windAmplitude)
        {
            return PackFloatBits(lhs.windAmplitude) < PackFloatBits(rhs.windAmplitude) ? -1 : 1;
        }
        if (lhs.windFrequency != rhs.windFrequency)
        {
            return PackFloatBits(lhs.windFrequency) < PackFloatBits(rhs.windFrequency) ? -1 : 1;
        }
        if (lhs.windStiffness != rhs.windStiffness)
        {
            return PackFloatBits(lhs.windStiffness) < PackFloatBits(rhs.windStiffness) ? -1 : 1;
        }
        if (lhs.windGustStrength != rhs.windGustStrength)
        {
            return PackFloatBits(lhs.windGustStrength) < PackFloatBits(rhs.windGustStrength) ? -1 : 1;
        }
        if (lhs.foliageGradientEnabled != rhs.foliageGradientEnabled)
        {
            return lhs.foliageGradientEnabled ? 1 : -1;
        }
        if (lhs.foliageRootColor.x != rhs.foliageRootColor.x)
        {
            return PackFloatBits(lhs.foliageRootColor.x) < PackFloatBits(rhs.foliageRootColor.x) ? -1 : 1;
        }
        if (lhs.foliageRootColor.y != rhs.foliageRootColor.y)
        {
            return PackFloatBits(lhs.foliageRootColor.y) < PackFloatBits(rhs.foliageRootColor.y) ? -1 : 1;
        }
        if (lhs.foliageRootColor.z != rhs.foliageRootColor.z)
        {
            return PackFloatBits(lhs.foliageRootColor.z) < PackFloatBits(rhs.foliageRootColor.z) ? -1 : 1;
        }
        if (lhs.foliageTipColor.x != rhs.foliageTipColor.x)
        {
            return PackFloatBits(lhs.foliageTipColor.x) < PackFloatBits(rhs.foliageTipColor.x) ? -1 : 1;
        }
        if (lhs.foliageTipColor.y != rhs.foliageTipColor.y)
        {
            return PackFloatBits(lhs.foliageTipColor.y) < PackFloatBits(rhs.foliageTipColor.y) ? -1 : 1;
        }
        if (lhs.foliageTipColor.z != rhs.foliageTipColor.z)
        {
            return PackFloatBits(lhs.foliageTipColor.z) < PackFloatBits(rhs.foliageTipColor.z) ? -1 : 1;
        }
        if (lhs.foliageGradientStrength != rhs.foliageGradientStrength)
        {
            return PackFloatBits(lhs.foliageGradientStrength) < PackFloatBits(rhs.foliageGradientStrength) ? -1 : 1;
        }
        if (lhs.foliageAlbedoInfluence != rhs.foliageAlbedoInfluence)
        {
            return PackFloatBits(lhs.foliageAlbedoInfluence) < PackFloatBits(rhs.foliageAlbedoInfluence) ? -1 : 1;
        }

        if (lhs.grassRenderEnabled != rhs.grassRenderEnabled)
        {
            return lhs.grassRenderEnabled ? 1 : -1;
        }
        if (lhs.isFoliage != rhs.isFoliage)
        {
            return lhs.isFoliage ? 1 : -1;
        }
        if (lhs.castShadows != rhs.castShadows)
        {
            return lhs.castShadows ? 1 : -1;
        }
        if (lhs.grassShaderAssetHigh != rhs.grassShaderAssetHigh)
        {
            return lhs.grassShaderAssetHigh < rhs.grassShaderAssetHigh ? -1 : 1;
        }
        if (lhs.grassShaderAssetLow != rhs.grassShaderAssetLow)
        {
            return lhs.grassShaderAssetLow < rhs.grassShaderAssetLow ? -1 : 1;
        }
        if (lhs.grassFloatCount != rhs.grassFloatCount)
        {
            return lhs.grassFloatCount < rhs.grassFloatCount ? -1 : 1;
        }
        for (u32 i = 0u; i < BindlessMeshDrawDesc::kMaxGrassFloatParameters; ++i)
        {
            if (lhs.grassFloatValues[i] != rhs.grassFloatValues[i])
            {
                return PackFloatBits(lhs.grassFloatValues[i]) < PackFloatBits(rhs.grassFloatValues[i]) ? -1 : 1;
            }
        }
        if (lhs.grassVectorCount != rhs.grassVectorCount)
        {
            return lhs.grassVectorCount < rhs.grassVectorCount ? -1 : 1;
        }
        for (u32 i = 0u; i < BindlessMeshDrawDesc::kMaxGrassVectorParameters; ++i)
        {
            if (lhs.grassVectorValues[i].x != rhs.grassVectorValues[i].x)
            {
                return PackFloatBits(lhs.grassVectorValues[i].x) < PackFloatBits(rhs.grassVectorValues[i].x) ? -1 : 1;
            }
            if (lhs.grassVectorValues[i].y != rhs.grassVectorValues[i].y)
            {
                return PackFloatBits(lhs.grassVectorValues[i].y) < PackFloatBits(rhs.grassVectorValues[i].y) ? -1 : 1;
            }
            if (lhs.grassVectorValues[i].z != rhs.grassVectorValues[i].z)
            {
                return PackFloatBits(lhs.grassVectorValues[i].z) < PackFloatBits(rhs.grassVectorValues[i].z) ? -1 : 1;
            }
            if (lhs.grassVectorValues[i].w != rhs.grassVectorValues[i].w)
            {
                return PackFloatBits(lhs.grassVectorValues[i].w) < PackFloatBits(rhs.grassVectorValues[i].w) ? -1 : 1;
            }
        }
        if (lhs.grassTextureCount != rhs.grassTextureCount)
        {
            return lhs.grassTextureCount < rhs.grassTextureCount ? -1 : 1;
        }
        for (u32 i = 0u; i < BindlessMeshDrawDesc::kMaxGrassTextureParameters; ++i)
        {
            if (lhs.grassTextureIndices[i] != rhs.grassTextureIndices[i])
            {
                return lhs.grassTextureIndices[i] < rhs.grassTextureIndices[i] ? -1 : 1;
            }
        }

        return 0;
    };

    auto sameMaterialState = [&](const Impl::SceneDrawItem& lhs, const Impl::SceneDrawItem& rhs)
    {
        return compareMaterialState(lhs, rhs) == 0;
    };

    // ── Opaque draws are sorted for instancing; transparent draws are
    //    sorted back-to-front to improve alpha compositing depth buildup. ──
    const u32 heavySortCount = std::min(m_impl->sceneDrawCount, genericSubmittedCount + foliageSubmittedCount);
    const auto bindlessSortStart = std::chrono::steady_clock::now();
    if (heavySortCount > 1u)
    {
        std::sort(
            m_impl->sceneDrawQueue,
            m_impl->sceneDrawQueue + heavySortCount,
            [compareMaterialState](const Impl::SceneDrawItem& a, const Impl::SceneDrawItem& b)
            {
                const bool aTransparent = (a.alphaType == 2u) || (a.materialType == 2u);
                const bool bTransparent = (b.alphaType == 2u) || (b.materialType == 2u);
                if (aTransparent != bTransparent)
                {
                    return !aTransparent;
                }

                if (aTransparent)
                {
                    if (a.transparentSortDistanceSq != b.transparentSortDistanceSq)
                    {
                        return a.transparentSortDistanceSq > b.transparentSortDistanceSq;
                    }

                    const i32 materialCmp = compareMaterialState(a, b);
                    if (materialCmp != 0)
                    {
                        return materialCmp < 0;
                    }

                    if (a.enableSkinning != b.enableSkinning)
                    {
                        return !a.enableSkinning;
                    }
                    if (a.debugDrawMode != b.debugDrawMode)
                    {
                        return a.debugDrawMode < b.debugDrawMode;
                    }
                    if (a.meshCacheIndex != b.meshCacheIndex)
                    {
                        return a.meshCacheIndex < b.meshCacheIndex;
                    }
                    if (a.indexOffset != b.indexOffset)
                    {
                        return a.indexOffset < b.indexOffset;
                    }
                    if (a.indexCount != b.indexCount)
                    {
                        return a.indexCount < b.indexCount;
                    }

                    return false;
                }

                if (a.enableSkinning != b.enableSkinning)
                {
                    return !a.enableSkinning;
                }
                if (a.debugDrawMode != b.debugDrawMode)
                {
                    return a.debugDrawMode < b.debugDrawMode;
                }
                if (a.meshCacheIndex != b.meshCacheIndex)
                {
                    return a.meshCacheIndex < b.meshCacheIndex;
                }
                if (a.indexOffset != b.indexOffset)
                {
                    return a.indexOffset < b.indexOffset;
                }
                if (a.indexCount != b.indexCount)
                {
                    return a.indexCount < b.indexCount;
                }

                return compareMaterialState(a, b) < 0;
            });
    }
    const auto bindlessSortEnd = std::chrono::steady_clock::now();
    bindlessStats.sortTimeMs = static_cast<f32>(
        std::chrono::duration<double, std::milli>(bindlessSortEnd - bindlessSortStart).count());

    auto canInstanceTogether = [&](const Impl::SceneDrawItem& lhs, const Impl::SceneDrawItem& rhs)
    {
        return lhs.meshCacheIndex == rhs.meshCacheIndex
            && lhs.indexOffset == rhs.indexOffset
            && lhs.indexCount == rhs.indexCount
            && lhs.enableSkinning == rhs.enableSkinning
            && lhs.useTerrainPipeline == rhs.useTerrainPipeline
            && lhs.castShadows == rhs.castShadows
            && lhs.debugDrawMode == rhs.debugDrawMode
            && sameMaterialState(lhs, rhs)
            && (((lhs.alphaType == 2u) || (lhs.materialType == 2u)) == ((rhs.alphaType == 2u) || (rhs.materialType == 2u)));
    };

    auto canShareIndirectGroup = [](const Impl::SceneDrawItem& lhs, const Impl::SceneDrawItem& rhs)
    {
        const bool lhsTransparent = (lhs.alphaType == 2u) || (lhs.materialType == 2u);
        const bool rhsTransparent = (rhs.alphaType == 2u) || (rhs.materialType == 2u);
        return lhs.meshCacheIndex == rhs.meshCacheIndex
            && lhs.enableSkinning == rhs.enableSkinning
            && lhs.useTerrainPipeline == rhs.useTerrainPipeline
            && lhs.castShadows == rhs.castShadows
            && lhs.debugDrawMode == rhs.debugDrawMode
            && lhs.isFoliage == rhs.isFoliage
            && lhs.grassRenderEnabled == rhs.grassRenderEnabled
            && lhsTransparent == rhsTransparent;
    };

    auto canMergeContiguousRanges = [&](const Impl::SceneDrawItem& lhs, const Impl::SceneDrawItem& rhs)
    {
        const bool lhsTransparent = (lhs.alphaType == 2u) || (lhs.materialType == 2u);
        const bool rhsTransparent = (rhs.alphaType == 2u) || (rhs.materialType == 2u);
        if (lhs.meshCacheIndex != rhs.meshCacheIndex
            || lhs.enableSkinning
            || rhs.enableSkinning
            || lhs.useTerrainPipeline != rhs.useTerrainPipeline
            || lhs.castShadows != rhs.castShadows
            || lhs.debugDrawMode != rhs.debugDrawMode
            || lhs.isFoliage != rhs.isFoliage
            || lhs.grassRenderEnabled != rhs.grassRenderEnabled
            || lhsTransparent != rhsTransparent
            || !sameMaterialState(lhs, rhs))
        {
            return false;
        }

        if (std::memcmp(lhs.model.Data(), rhs.model.Data(), sizeof(f32) * 16) != 0)
        {
            return false;
        }

        const u64 lhsRangeEnd = static_cast<u64>(lhs.indexOffset) + static_cast<u64>(lhs.indexCount);
        return lhsRangeEnd == static_cast<u64>(rhs.indexOffset);
    };

    VulkanBuffer& frameIndirect = m_impl->sceneIndirectBuffers[m_currentFrame];
    if (frameIndirect.buffer == VK_NULL_HANDLE)
    {
        frameIndirect = m_impl->memory.CreateBuffer(
            sizeof(VkDrawIndexedIndirectCommand) * kMaxSceneDrawsPerFrame,
            VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
            MemoryLocation::HostCoherent);
    }

    if (frameIndirect.buffer == VK_NULL_HANDLE || frameIndirect.mappedData == nullptr)
    {
        return;
    }

    auto* indirectCommands = static_cast<VkDrawIndexedIndirectCommand*>(frameIndirect.mappedData);
    u32 indirectCommandCount = 0;
    for (u32 drawIndex = 0; drawIndex < m_impl->sceneDrawCount;)
    {
        const auto& draw = m_impl->sceneDrawQueue[drawIndex];
        u32 instanceRunEnd = drawIndex + 1;
        while (instanceRunEnd < m_impl->sceneDrawCount && canInstanceTogether(draw, m_impl->sceneDrawQueue[instanceRunEnd]))
        {
            ++instanceRunEnd;
        }

        VkDrawIndexedIndirectCommand& cmd = indirectCommands[indirectCommandCount];
        cmd.indexCount = draw.indexCount;
        cmd.instanceCount = instanceRunEnd - drawIndex;
        cmd.firstIndex = draw.indexOffset;
        cmd.vertexOffset = 0;
        cmd.firstInstance = drawIndex;

        u32 commandDrawEnd = instanceRunEnd;
        if (cmd.instanceCount == 1)
        {
            while (commandDrawEnd < m_impl->sceneDrawCount)
            {
                const auto& prevDraw = m_impl->sceneDrawQueue[commandDrawEnd - 1u];
                const auto& nextDraw = m_impl->sceneDrawQueue[commandDrawEnd];
                if (!canMergeContiguousRanges(prevDraw, nextDraw))
                {
                    break;
                }

                const u64 mergedIndexCount = static_cast<u64>(cmd.indexCount) + static_cast<u64>(nextDraw.indexCount);
                if (mergedIndexCount > 0xffffffffull)
                {
                    break;
                }

                cmd.indexCount = static_cast<u32>(mergedIndexCount);
                ++commandDrawEnd;
            }
        }

        m_impl->sceneIndirectCommandFirstDraw[indirectCommandCount] = drawIndex;
        ++indirectCommandCount;
        drawIndex = commandDrawEnd;
    }
    m_impl->sceneIndirectCommandCount = indirectCommandCount;

    u32 instancedBatchCount = 0;
    if (m_impl->sceneIndirectCommandCount > 0)
    {
        for (u32 commandIndex = 0; commandIndex < m_impl->sceneIndirectCommandCount;)
        {
            const auto& draw = m_impl->sceneDrawQueue[m_impl->sceneIndirectCommandFirstDraw[commandIndex]];
            ++instancedBatchCount;
            u32 runEnd = commandIndex + 1;
            while (runEnd < m_impl->sceneIndirectCommandCount)
            {
                const auto& nextDraw = m_impl->sceneDrawQueue[m_impl->sceneIndirectCommandFirstDraw[runEnd]];
                if (!canShareIndirectGroup(draw, nextDraw))
                {
                    break;
                }
                ++runEnd;
            }
            commandIndex = runEnd;
        }
    }
    m_impl->frameInstancedBatchCount = instancedBatchCount;

    m_impl->selectedSceneDrawCount = 0;

    const bool taaModeActive = IsTaaMode(m_impl->postProcessSettings.antiAliasingMode) &&
        m_impl->offscreenEnabled &&
        m_impl->viewportWidth > 0 &&
        m_impl->viewportHeight > 0;

    const Mat4x4 baseViewProj = Mat4x4(m_impl->projMatrix * m_impl->viewMatrix);
    Mat4x4 rasterProj = m_impl->projMatrix;
    Mat4x4 rasterViewProj = baseViewProj;
    Mat4x4 currUnjitteredViewProj = baseViewProj;
    Mat4x4 prevUnjitteredViewProj = baseViewProj;
    f32 currJitterNdcX = 0.0f;
    f32 currJitterNdcY = 0.0f;
    f32 prevJitterNdcX = 0.0f;
    f32 prevJitterNdcY = 0.0f;

    if (taaModeActive)
    {
        const u32 taaPhase = static_cast<u32>((m_impl->beginFrameAccepted % 8ull) + 1ull);
        const f32 haltonX = HaltonSequence(taaPhase, 2u) - 0.5f;
        const f32 haltonY = HaltonSequence(taaPhase, 3u) - 0.5f;

        currJitterNdcX = (2.0f * haltonX * kTaaJitterScale) / static_cast<f32>(m_impl->viewportWidth);
        currJitterNdcY = (2.0f * haltonY * kTaaJitterScale) / static_cast<f32>(m_impl->viewportHeight);
        rasterProj = BuildJitteredProjection(m_impl->projMatrix, currJitterNdcX, currJitterNdcY);
        rasterViewProj = Mat4x4(rasterProj * m_impl->viewMatrix);

        const bool canUseTemporalState = m_impl->taaCameraStateValid && m_impl->taaHistoryValid;
        if (canUseTemporalState)
        {
            prevUnjitteredViewProj = m_impl->taaPrevUnjitteredViewProjection;
            prevJitterNdcX = m_impl->taaPrevJitterNdcX;
            prevJitterNdcY = m_impl->taaPrevJitterNdcY;
        }
        else
        {
            prevUnjitteredViewProj = currUnjitteredViewProj;
            prevJitterNdcX = currJitterNdcX;
            prevJitterNdcY = currJitterNdcY;
            m_impl->taaHistoryValid = false;
        }
    }
    else
    {
        m_impl->taaHistoryValid = false;
    }

    // ── Upload transforms (MVP + model) ──────────────────────────────────
    // PERF: Use memcpy instead of per-element copy.  For a dense scene with
    // thousands of draws this eliminates a significant inner-loop overhead.

    const auto uvNow = std::chrono::steady_clock::now();
    const f32 uvTimeSeconds = static_cast<f32>(
        std::chrono::duration<double>(uvNow - m_impl->statsStartTime).count());

    if (!m_impl->windTimeInitialized)
    {
        m_impl->windLastUpdateTime = uvNow;
        m_impl->windTimeInitialized = true;
    }
    const f32 windDeltaTime = std::max(
        0.0f,
        static_cast<f32>(std::chrono::duration<double>(uvNow - m_impl->windLastUpdateTime).count()));
    m_impl->windLastUpdateTime = uvNow;
    if (m_impl->windSettings.enabled && !m_impl->windSettings.freezeTime)
    {
        m_impl->windTimeSeconds += windDeltaTime;
    }

    for (u32 i = 0; i < m_impl->sceneDrawCount; ++i)
    {
        const auto& draw = m_impl->sceneDrawQueue[i];
        const Mat4x4 mvp = Mat4x4(rasterViewProj * draw.model);

        if ((draw.editorSelectionFlags & 1u) != 0u)
        {
            m_impl->selectedSceneDrawIndices[m_impl->selectedSceneDrawCount++] = i;
        }

        std::memcpy(m_impl->sceneGpuTransforms[i].mvp,   mvp.Data(),        64);
        std::memcpy(m_impl->sceneGpuTransforms[i].model, draw.model.Data(), 64);
        m_impl->sceneGpuTransforms[i].skinning[0] = draw.enableSkinning ? draw.bonePaletteOffset : 0u;
        m_impl->sceneGpuTransforms[i].skinning[1] = draw.enableSkinning ? draw.boneCount : 0u;
        m_impl->sceneGpuTransforms[i].skinning[2] = draw.enableSkinning ? 1u : 0u;
        m_impl->sceneGpuTransforms[i].skinning[3] = 0u;

        const u64 meshKey = m_impl->sceneMeshCache[draw.meshCacheIndex].meshKey;
        const u32 meshSeedA = static_cast<u32>(meshKey & 0xFFFFFFFFull);
        const u32 meshSeedB = static_cast<u32>((meshKey >> 32u) & 0xFFFFFFFFull);
        const u32 drawSeed = HashU32(meshSeedA ^ HashU32(meshSeedB) ^ HashU32(i + 1u));

        m_impl->sceneGpuTransforms[i].windPhase = HashToRange(drawSeed ^ 0x13579BDFu, 0.0f, 100.0f);
        m_impl->sceneGpuTransforms[i].windStrength = HashToRange(drawSeed ^ 0x2468ACE1u, 0.8f, 1.2f);
        m_impl->sceneGpuTransforms[i].windDirOffset = HashToRange(drawSeed ^ 0xA5A5A5A5u, -0.35f, 0.35f);
        m_impl->sceneGpuTransforms[i].windPad0 = 0.0f;
        m_impl->sceneGpuTransforms[i].windTime = m_impl->windTimeSeconds;
        m_impl->sceneGpuTransforms[i].windSpeed = m_impl->windSettings.speed;
        m_impl->sceneGpuTransforms[i].windGlobalStrength = m_impl->windSettings.strength;
        m_impl->sceneGpuTransforms[i].windEnabled = m_impl->windSettings.enabled ? 1.0f : 0.0f;
        m_impl->sceneGpuTransforms[i].windDirection[0] = m_impl->windSettings.direction.x;
        m_impl->sceneGpuTransforms[i].windDirection[1] = m_impl->windSettings.direction.y;
        m_impl->sceneGpuTransforms[i].windPad1[0] = 0.0f;
        m_impl->sceneGpuTransforms[i].windPad1[1] = 0.0f;

        auto& mat = m_impl->sceneGpuMaterials[i];
        mat.textureIndex = draw.textureIndex;
        mat.baseColor[0] = draw.baseColor.x;
        mat.baseColor[1] = draw.baseColor.y;
        mat.baseColor[2] = draw.baseColor.z;
        mat.baseColor[3] = draw.baseColor.w;
        mat.materialType = draw.materialType;
        mat.materialFlags = (draw.twoSided || draw.grassRenderEnabled) ? 1u : 0u;
        mat.roughness = draw.roughness;
        mat.specular = draw.specular;
        mat.metallic = draw.metallic;
        mat.alphaType = draw.alphaType;
        mat.alphaCutoff = draw.alphaCutoff;
        mat.uvType = draw.uvType;
        mat.uvTiling[0] = draw.uvTiling.x;
        mat.uvTiling[1] = draw.uvTiling.y;
        mat.uvOffset[0] = draw.uvOffset.x + draw.uvScrollSpeed.x * uvTimeSeconds;
        mat.uvOffset[1] = draw.uvOffset.y + draw.uvScrollSpeed.y * uvTimeSeconds;
        mat.uvScrollSpeed[0] = draw.uvScrollSpeed.x;
        mat.uvScrollSpeed[1] = draw.uvScrollSpeed.y;
        mat.uvRotationSpeed = draw.uvRotationSpeed * uvTimeSeconds;
        mat.windAmplitude = draw.windAmplitude;
        mat.windFrequency = draw.windFrequency;
        mat.windStiffness = draw.windStiffness;
        mat.emissiveColor[0] = draw.emissiveColor.x;
        mat.emissiveColor[1] = draw.emissiveColor.y;
        mat.emissiveColor[2] = draw.emissiveColor.z;
        mat.emissiveColor[3] = draw.emissiveIntensity;
        mat.emissiveTextureIndex = draw.emissiveTextureIndex;
        mat.windEnabled = draw.windEnabled ? 1u : 0u;
        mat.windDistributionType = draw.windDistributionType;
        mat.windGustStrength = draw.windGustStrength;
        mat.foliageGradientEnabled = draw.foliageGradientEnabled ? 1u : 0u;
        mat.foliageAlbedoInfluence = std::clamp(draw.foliageAlbedoInfluence, 0.0f, 1.0f);
        mat.foliageGradientPadding[0] = 0u;
        mat.foliageGradientPadding[1] = 0u;
        mat.foliageRootColor[0] = draw.foliageRootColor.x;
        mat.foliageRootColor[1] = draw.foliageRootColor.y;
        mat.foliageRootColor[2] = draw.foliageRootColor.z;
        mat.foliageRootColor[3] = 1.0f;
        mat.foliageTipColor[0] = draw.foliageTipColor.x;
        mat.foliageTipColor[1] = draw.foliageTipColor.y;
        mat.foliageTipColor[2] = draw.foliageTipColor.z;
        mat.foliageTipColor[3] = 1.0f;
        mat.foliageGradientStrength = std::clamp(draw.foliageGradientStrength, 0.0f, 1.0f);
        mat.foliageGradientPad[0] = 0.0f;
        mat.foliageGradientPad[1] = 0.0f;
        mat.foliageGradientPad[2] = 0.0f;

        auto& selection = m_impl->sceneGpuSelection[i];
        selection.objectId = draw.editorSelectionObjectId;
        selection.flags = draw.editorSelectionFlags;
        selection.pad0 = 0;
        selection.pad1 = 0;

        auto& drawParameters = m_impl->sceneGpuDrawParameters[i];
        drawParameters.materialIndex = i;
        drawParameters.selectionIndex = i;
        drawParameters.terrainPaintLayerCount = draw.terrainPaintLayerCount;
        drawParameters.terrainSplatMapCount = draw.terrainSplatMapCount;
        std::memcpy(
            drawParameters.terrainSplatTextureIndices,
            draw.terrainSplatTextureIndices,
            sizeof(drawParameters.terrainSplatTextureIndices));
        std::memcpy(
            drawParameters.terrainLayerAlbedoTextureIndices,
            draw.terrainLayerAlbedoTextureIndices,
            sizeof(drawParameters.terrainLayerAlbedoTextureIndices));
        std::memcpy(
            drawParameters.terrainLayerNormalTextureIndices,
            draw.terrainLayerNormalTextureIndices,
            sizeof(drawParameters.terrainLayerNormalTextureIndices));
        std::memcpy(
            drawParameters.terrainLayerOrmTextureIndices,
            draw.terrainLayerOrmTextureIndices,
            sizeof(drawParameters.terrainLayerOrmTextureIndices));
        for (u32 layerIndex = 0u; layerIndex < BindlessMeshDrawDesc::kMaxTerrainPaintLayers; ++layerIndex)
        {
            drawParameters.terrainLayerBaseColors[layerIndex][0] = draw.terrainLayerBaseColors[layerIndex].x;
            drawParameters.terrainLayerBaseColors[layerIndex][1] = draw.terrainLayerBaseColors[layerIndex].y;
            drawParameters.terrainLayerBaseColors[layerIndex][2] = draw.terrainLayerBaseColors[layerIndex].z;
            drawParameters.terrainLayerBaseColors[layerIndex][3] = draw.terrainLayerBaseColors[layerIndex].w;
        }
        std::memcpy(
            drawParameters.terrainLayerTiling,
            draw.terrainLayerTiling,
            sizeof(drawParameters.terrainLayerTiling));
        drawParameters.grassRenderEnabled = draw.grassRenderEnabled ? 1u : 0u;
        drawParameters.grassShaderAssetHigh = draw.grassShaderAssetHigh;
        drawParameters.grassShaderAssetLow = draw.grassShaderAssetLow;
        drawParameters.grassFloatCount = std::min(
            draw.grassFloatCount,
            BindlessMeshDrawDesc::kMaxGrassFloatParameters);
        drawParameters.grassVectorCount = std::min(
            draw.grassVectorCount,
            BindlessMeshDrawDesc::kMaxGrassVectorParameters);
        drawParameters.grassTextureCount = std::min(
            draw.grassTextureCount,
            BindlessMeshDrawDesc::kMaxGrassTextureParameters);
        std::memcpy(
            drawParameters.grassFloatValues,
            draw.grassFloatValues,
            sizeof(drawParameters.grassFloatValues));
        for (u32 vectorIndex = 0u; vectorIndex < BindlessMeshDrawDesc::kMaxGrassVectorParameters; ++vectorIndex)
        {
            drawParameters.grassVectorValues[vectorIndex][0] = draw.grassVectorValues[vectorIndex].x;
            drawParameters.grassVectorValues[vectorIndex][1] = draw.grassVectorValues[vectorIndex].y;
            drawParameters.grassVectorValues[vectorIndex][2] = draw.grassVectorValues[vectorIndex].z;
            drawParameters.grassVectorValues[vectorIndex][3] = draw.grassVectorValues[vectorIndex].w;
        }
        std::memcpy(
            drawParameters.grassTextureIndices,
            draw.grassTextureIndices,
            sizeof(drawParameters.grassTextureIndices));
    }

    m_impl->bindless.UpdateTransforms(
        m_currentFrame, m_impl->sceneGpuTransforms, m_impl->sceneDrawCount);
    m_impl->bindless.UpdateMaterials(
        m_currentFrame, m_impl->sceneGpuMaterials, m_impl->sceneDrawCount);
    m_impl->bindless.UpdateSelectionMetadata(
        m_currentFrame, m_impl->sceneGpuSelection, m_impl->sceneDrawCount);
    m_impl->bindless.UpdateDrawParameters(
        m_currentFrame, m_impl->sceneGpuDrawParameters, m_impl->sceneDrawCount);
    m_impl->bindless.UpdateBoneMatrices(
        m_currentFrame, m_impl->sceneGpuBoneMatrices, m_impl->sceneGpuBoneMatrixCount);

    // ── Build & upload scene data (camera, lighting, shadows) ────────────

    // CSM is debug-only: only compute cascade data when debug CSM is explicitly enabled.
    const bool doCsmDebug = m_impl->csmDebugEnabled && m_impl->shadowReady &&
                            m_impl->lightCastShadows;
    // RT shadows are always the primary system when available.
    const bool doRTShadows =
        m_impl->rtShadowFeatureToggles.enableVisibility &&
        m_impl->rtShadowReady &&
        m_impl->lightCastShadows;
    const bool doShadows = doRTShadows || doCsmDebug;

    u32 rtTlasInstances = 0;
    u32 rtRayQueriesPerFrame = 0;
    u32 rtShadowRaysPerFrame = 0;
    bool usedCurrentDepthPrepassForRT = false;

    if (doCsmDebug)
    {
        ComputeCascadeData();

        if (m_impl->shadowAtlasTexIndex == kInvalidIndex)
        {
            static_cast<void>(m_impl->RegisterOrUpdateBindlessTextureSlot(
                m_impl->shadowAtlasTexIndex,
                m_impl->shadowAtlas.view,
                m_impl->shadowSampler,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                "shadowAtlas"));
        }
    }

    GpuSceneData sceneData{};
    std::memcpy(sceneData.viewMatrix,     m_impl->viewMatrix.Data(),     64);
    std::memcpy(sceneData.projMatrix,     rasterProj.Data(),             64);
    std::memcpy(sceneData.viewProjMatrix, rasterViewProj.Data(),         64);

    sceneData.cameraPosition[0] = m_impl->cameraPosition.x;
    sceneData.cameraPosition[1] = m_impl->cameraPosition.y;
    sceneData.cameraPosition[2] = m_impl->cameraPosition.z;
    sceneData.cameraPosition[3] = 0.0f;

    sceneData.lightDirection[0] = m_impl->lightDirection.x;
    sceneData.lightDirection[1] = m_impl->lightDirection.y;
    sceneData.lightDirection[2] = m_impl->lightDirection.z;
    sceneData.lightDirection[3] = m_impl->lightIntensity;

    sceneData.lightColor[0] = m_impl->lightColor.x;
    sceneData.lightColor[1] = m_impl->lightColor.y;
    sceneData.lightColor[2] = m_impl->lightColor.z;
    sceneData.lightColor[3] = doShadows ? 1.0f : 0.0f;

    sceneData.skylightColorIntensity[0] = m_impl->skylight.color.x;
    sceneData.skylightColorIntensity[1] = m_impl->skylight.color.y;
    sceneData.skylightColorIntensity[2] = m_impl->skylight.color.z;
    sceneData.skylightColorIntensity[3] = m_impl->skylight.intensity;

    sceneData.localLightCounts[0] = static_cast<f32>(m_impl->pointLightCount);
    sceneData.localLightCounts[1] = static_cast<f32>(m_impl->spotLightCount);
    sceneData.localLightCounts[2] = 0.0f;
    sceneData.localLightCounts[3] = 0.0f;

    for (u32 i = 0; i < kMaxPointLights; ++i)
    {
        const PointLightData& light = (i < m_impl->pointLightCount)
            ? m_impl->pointLights[i]
            : PointLightData{};
        sceneData.pointPosRadius[i][0] = light.position.x;
        sceneData.pointPosRadius[i][1] = light.position.y;
        sceneData.pointPosRadius[i][2] = light.position.z;
        sceneData.pointPosRadius[i][3] = std::max(light.radius, 0.0f);

        sceneData.pointColorIntensity[i][0] = light.color.x;
        sceneData.pointColorIntensity[i][1] = light.color.y;
        sceneData.pointColorIntensity[i][2] = light.color.z;
        sceneData.pointColorIntensity[i][3] = std::max(light.intensity, 0.0f);
    }

    for (u32 i = 0; i < kMaxSpotLights; ++i)
    {
        const SpotLightData& light = (i < m_impl->spotLightCount)
            ? m_impl->spotLights[i]
            : SpotLightData{};
        const Vec3 dir = light.direction.NormalizedSafe();
        const f32 cosInner = std::cos(std::max(light.innerAngle, 0.0f));
        const f32 cosOuter = std::cos(std::max(light.outerAngle, 0.0f));
        const f32 coneInv = 1.0f / std::max(cosInner - cosOuter, 1e-4f);

        sceneData.spotPosRange[i][0] = light.position.x;
        sceneData.spotPosRange[i][1] = light.position.y;
        sceneData.spotPosRange[i][2] = light.position.z;
        sceneData.spotPosRange[i][3] = std::max(light.range, 0.0f);

        sceneData.spotDirCosOuter[i][0] = dir.x;
        sceneData.spotDirCosOuter[i][1] = dir.y;
        sceneData.spotDirCosOuter[i][2] = dir.z;
        sceneData.spotDirCosOuter[i][3] = cosOuter;

        sceneData.spotColorIntensity[i][0] = light.color.x;
        sceneData.spotColorIntensity[i][1] = light.color.y;
        sceneData.spotColorIntensity[i][2] = light.color.z;
        sceneData.spotColorIntensity[i][3] = std::max(light.intensity, 0.0f);

        sceneData.spotConeParams[i][0] = coneInv;
        sceneData.spotConeParams[i][1] = 0.0f;
        sceneData.spotConeParams[i][2] = 0.0f;
        sceneData.spotConeParams[i][3] = 0.0f;
    }

    sceneData.skyboxGradientTop[0] = m_impl->skybox.gradientTopColor.x;
    sceneData.skyboxGradientTop[1] = m_impl->skybox.gradientTopColor.y;
    sceneData.skyboxGradientTop[2] = m_impl->skybox.gradientTopColor.z;
    sceneData.skyboxGradientTop[3] = 0.0f;
    sceneData.skyboxGradientHorizon[0] = m_impl->skybox.gradientHorizonColor.x;
    sceneData.skyboxGradientHorizon[1] = m_impl->skybox.gradientHorizonColor.y;
    sceneData.skyboxGradientHorizon[2] = m_impl->skybox.gradientHorizonColor.z;
    sceneData.skyboxGradientHorizon[3] = 0.0f;
    sceneData.skyboxGradientBottom[0] = m_impl->skybox.gradientBottomColor.x;
    sceneData.skyboxGradientBottom[1] = m_impl->skybox.gradientBottomColor.y;
    sceneData.skyboxGradientBottom[2] = m_impl->skybox.gradientBottomColor.z;
    sceneData.skyboxGradientBottom[3] = 0.0f;
    sceneData.skyboxParams[0] = static_cast<f32>(static_cast<u32>(m_impl->skybox.mode));
    sceneData.skyboxParams[1] = std::max(m_impl->skybox.gradientExponent, 0.01f);
    sceneData.skyboxParams[2] = m_impl->skybox.cubemapExposure;
    sceneData.skyboxParams[3] = m_impl->skybox.ambientIntensity;
    for (u32 i = 0; i < 4; ++i)
    {
        sceneData.skyboxCubemapFacesA[i] = m_impl->skybox.cubemapTextureIndices[i];
    }
    sceneData.skyboxCubemapFacesB[0] = m_impl->skybox.cubemapTextureIndices[4];
    sceneData.skyboxCubemapFacesB[1] = m_impl->skybox.cubemapTextureIndices[5];
    sceneData.skyboxCubemapFacesB[2] = SkyboxData::kInvalidTextureIndex;
    sceneData.skyboxCubemapFacesB[3] = SkyboxData::kInvalidTextureIndex;
    sceneData.skyboxCubemapTintAmbient[0] = m_impl->skybox.cubemapTint.x;
    sceneData.skyboxCubemapTintAmbient[1] = m_impl->skybox.cubemapTint.y;
    sceneData.skyboxCubemapTintAmbient[2] = m_impl->skybox.cubemapTint.z;
    sceneData.skyboxCubemapTintAmbient[3] = 0.0f;
    sceneData.skyboxAmbientColor[0] = m_impl->skybox.ambientColor.x;
    sceneData.skyboxAmbientColor[1] = m_impl->skybox.ambientColor.y;
    sceneData.skyboxAmbientColor[2] = m_impl->skybox.ambientColor.z;
    sceneData.skyboxAmbientColor[3] = 0.0f;

    for (u32 i = 0; i < 4; ++i)
    {
        sceneData.iblDiffuseFacesA[i] = m_impl->skylight.cubemapTextureIndices[i];
        sceneData.iblSpecularFacesA[i] = m_impl->skylight.cubemapTextureIndices[i];
    }
    sceneData.iblDiffuseFacesB[0] = m_impl->skylight.cubemapTextureIndices[4];
    sceneData.iblDiffuseFacesB[1] = m_impl->skylight.cubemapTextureIndices[5];
    sceneData.iblSpecularFacesB[0] = m_impl->skylight.cubemapTextureIndices[4];
    sceneData.iblSpecularFacesB[1] = m_impl->skylight.cubemapTextureIndices[5];
    sceneData.iblDiffuseFacesB[2] = SkylightData::kInvalidTextureIndex;
    sceneData.iblDiffuseFacesB[3] = SkylightData::kInvalidTextureIndex;
    sceneData.iblSpecularFacesB[2] = SkylightData::kInvalidTextureIndex;
    sceneData.iblSpecularFacesB[3] = SkylightData::kInvalidTextureIndex;
    sceneData.iblTintIntensity[0] = m_impl->skylight.color.x;
    sceneData.iblTintIntensity[1] = m_impl->skylight.color.y;
    sceneData.iblTintIntensity[2] = m_impl->skylight.color.z;
    sceneData.iblTintIntensity[3] = m_impl->skylight.intensity;
    sceneData.iblParams[0] = m_impl->skybox.enabled ? 1u : 0u;
    sceneData.iblParams[1] = static_cast<u32>(m_impl->skylight.sourceType);
    sceneData.iblParams[2] = SkylightData::kInvalidTextureIndex;
    sceneData.iblParams[3] = 0u;

    sceneData.ssaoParams[0] = m_impl->ssaoEnabled ? 1.0f : 0.0f;
    sceneData.ssaoParams[1] = m_impl->ssaoRadius;
    sceneData.ssaoParams[2] = m_impl->ssaoBias;
    sceneData.ssaoParams[3] = m_impl->ssaoIntensity;
    const f32 exposureMode = !m_impl->postProcessSettings.enableExposure
        ? 0.0f
        : (m_impl->postProcessSettings.autoExposure ? 2.0f : 1.0f);
    sceneData.postProcessParamsA[0] = m_impl->postProcessSettings.enableFog ? 1.0f : 0.0f;
    sceneData.postProcessParamsA[1] = m_impl->postProcessSettings.fogDensity;
    sceneData.postProcessParamsA[2] = exposureMode;
    sceneData.postProcessParamsA[3] = m_impl->postProcessSettings.exposure;
    sceneData.postProcessParamsB[0] = m_impl->postProcessSettings.enableToneMapping ? 1.0f : 0.0f;
    sceneData.postProcessParamsB[1] = m_impl->postProcessSettings.enableGammaCorrection ? 1.0f : 0.0f;
    sceneData.postProcessParamsB[2] = m_impl->postProcessSettings.gamma;
    sceneData.postProcessParamsB[3] = m_impl->postProcessSettings.saturation;
    sceneData.postProcessParamsC[0] = m_impl->postProcessSettings.fogColor.x;
    sceneData.postProcessParamsC[1] = m_impl->postProcessSettings.fogColor.y;
    sceneData.postProcessParamsC[2] = m_impl->postProcessSettings.fogColor.z;
    sceneData.postProcessParamsC[3] = m_impl->postProcessSettings.enableColorGrading ? 1.0f : 0.0f;
    sceneData.postProcessParamsD[0] = m_impl->postProcessSettings.enableBloom ? 1.0f : 0.0f;
    sceneData.postProcessParamsD[1] = m_impl->postProcessSettings.bloomThreshold;
    sceneData.postProcessParamsD[2] = m_impl->postProcessSettings.bloomIntensity;
    sceneData.postProcessParamsD[3] = 0.0f;

    // RT shadow params are ALWAYS populated when RT is ready.
    // RT is the primary/default shadow system.
    sceneData.rtShadowParams[0] = static_cast<f32>(m_impl->rtShadowTexIndex);
    sceneData.rtShadowParams[1] =
        (doRTShadows && m_impl->rtShadowValid &&
         m_impl->rtShadowTexIndex != kInvalidIndex && !m_impl->csmDebugEnabled)
            ? 1.0f
            : 0.0f;
    sceneData.rtShadowParams[2] = m_impl->shadowDistance;
    sceneData.rtShadowParams[3] = m_impl->rtShadowFeatureToggles.enableIntensityRemap ? 0.3f : 0.0f;
    const Mat4x4& rtSampleVP = m_impl->rtShadowSampleViewProj;
    std::memcpy(sceneData.rtShadowViewProj, rtSampleVP.Data(), 64);
    sceneData.editorSelectionColor[0] = m_impl->editorSelectionConfig.outlineColor.x;
    sceneData.editorSelectionColor[1] = m_impl->editorSelectionConfig.outlineColor.y;
    sceneData.editorSelectionColor[2] = m_impl->editorSelectionConfig.outlineColor.z;
    sceneData.editorSelectionColor[3] = m_impl->editorSelectionConfig.enabled ? 1.0f : 0.0f;
    sceneData.editorSelectionParams[0] = m_impl->editorSelectionConfig.outlineThickness;
    sceneData.editorSelectionParams[1] = 0.0f;
    sceneData.editorSelectionParams[2] = 0.0f;
    sceneData.editorSelectionParams[3] = 0.0f;

    static u32 s_rtShadowDiagCounter = 0;
   // if ((s_rtShadowDiagCounter++ % 120u) == 0u)
   // {
   //     GEN_LOG_INFO(Core::Log::Category::Renderer,
   //         "[RTShadowDiag] cast=%u rtReady=%u rtValid=%u rtTex=%u rtEnable=%.1f csmDebug=%u draws=%u",
    //        m_impl->lightCastShadows ? 1u : 0u,
    //        m_impl->rtShadowReady ? 1u : 0u,
    //        m_impl->rtShadowValid ? 1u : 0u,
    //        m_impl->rtShadowTexIndex,
    //        static_cast<f64>(sceneData.rtShadowParams[1]),
    //        m_impl->csmDebugEnabled ? 1u : 0u,
    //        m_impl->sceneDrawCount);
   // }

    // CSM data only populated in debug CSM mode.
    if (doCsmDebug)
    {
        for (u32 c = 0; c < Impl::kShadowCascadeCount; ++c)
        {
            std::memcpy(sceneData.cascadeViewProj[c],
                        m_impl->cascadeViewProj[c].Data(), 64);
        }

        sceneData.cascadeSplits[0] = m_impl->cascadeSplitDistances[0];
        sceneData.cascadeSplits[1] = m_impl->cascadeSplitDistances[1];
        sceneData.cascadeSplits[2] = m_impl->cascadeSplitDistances[2];
        sceneData.cascadeSplits[3] = m_impl->cascadeSplitDistances[3];

        sceneData.shadowParams[0] = static_cast<f32>(m_impl->shadowAtlasTexIndex);
        sceneData.shadowParams[1] = m_impl->shadowBias;
        sceneData.shadowParams[2] = static_cast<f32>(Impl::kShadowAtlasSize);
        sceneData.shadowParams[3] = m_impl->shadowNormalBias;

        sceneData.shadowCascadeCount[0] =
            static_cast<f32>(Impl::kShadowCascadeCount);

        // Force RT off in shader when CSM debug is active
        sceneData.rtShadowParams[1] = 0.0f;
    }

    // ── CSM shadow pass (DEBUG ONLY — only when explicitly enabled) ─────

    if (doCsmDebug)
    {
        RecordShadowPass();
    }

    // ── RT Shadow dispatch (PRIMARY shadow system) ───────────────────────
    // RT shadows are always the primary path. Uses the previous frame's
    // depth buffer for world-position reconstruction.
    // One frame of latency is imperceptible at interactive framerates.

    if (m_impl->rtShadowReady && m_impl->lightCastShadows && !m_impl->csmDebugEnabled &&
        m_impl->offscreenEnabled &&
        m_impl->viewportDepth.image != VK_NULL_HANDLE)
    {
        VkCommandBuffer vkCmd = m_impl->commands.PrimaryCommandBuffer(m_currentFrame);

        if (m_impl->viewportWidth > 0 && m_impl->viewportHeight > 0 &&
            m_impl->viewportColor.image != VK_NULL_HANDLE)
        {
            const u32 vpW = m_impl->viewportWidth;
            const u32 vpH = m_impl->viewportHeight;

            VkImageMemoryBarrier2 colorBarrier{};
            colorBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            colorBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            colorBarrier.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            colorBarrier.oldLayout     = m_impl->viewportColorLayout;
            colorBarrier.newLayout     = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            colorBarrier.image         = m_impl->viewportColor.image;
            colorBarrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

            if (m_impl->viewportColorLayout == VK_IMAGE_LAYOUT_UNDEFINED)
            {
                colorBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_NONE;
                colorBarrier.srcAccessMask = VK_ACCESS_2_NONE;
            }
            else if (m_impl->viewportColorLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
            {
                colorBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                colorBarrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            }
            else
            {
                colorBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                colorBarrier.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            }

            VkImageMemoryBarrier2 depthBarrier{};
            depthBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            depthBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT;
            depthBarrier.dstAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
            depthBarrier.oldLayout     = m_impl->viewportDepthLayout;
            depthBarrier.newLayout     = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            depthBarrier.image         = m_impl->viewportDepth.image;
            depthBarrier.subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 };

            if (m_impl->viewportDepthLayout == VK_IMAGE_LAYOUT_UNDEFINED)
            {
                depthBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_NONE;
                depthBarrier.srcAccessMask = VK_ACCESS_2_NONE;
            }
            else if (m_impl->viewportDepthLayout == VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL)
            {
                depthBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                                             VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
                depthBarrier.srcAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
            }
            else
            {
                depthBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                                             VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                depthBarrier.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            }

            VkImageMemoryBarrier2 prepassBarriers[] = { colorBarrier, depthBarrier };
            VkDependencyInfo prepassDep{};
            prepassDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            prepassDep.imageMemoryBarrierCount = 2;
            prepassDep.pImageMemoryBarriers = prepassBarriers;
            vkCmdPipelineBarrier2(vkCmd, &prepassDep);

            VkRenderingAttachmentInfo prepassColorAtt{};
            prepassColorAtt.sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            prepassColorAtt.imageView   = m_impl->viewportColor.view;
            prepassColorAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            prepassColorAtt.loadOp      = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            prepassColorAtt.storeOp     = VK_ATTACHMENT_STORE_OP_STORE;

            VkRenderingAttachmentInfo prepassDepthAtt{};
            prepassDepthAtt.sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            prepassDepthAtt.imageView   = m_impl->viewportDepth.view;
            prepassDepthAtt.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            prepassDepthAtt.loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR;
            prepassDepthAtt.storeOp     = VK_ATTACHMENT_STORE_OP_STORE;
            prepassDepthAtt.clearValue.depthStencil = { 0.0f, 0 };

            VkRenderingInfo prepassInfo{};
            prepassInfo.sType                = VK_STRUCTURE_TYPE_RENDERING_INFO;
            prepassInfo.renderArea           = { {0, 0}, {vpW, vpH} };
            prepassInfo.layerCount           = 1;
            prepassInfo.colorAttachmentCount = 1;
            prepassInfo.pColorAttachments    = &prepassColorAtt;
            prepassInfo.pDepthAttachment     = &prepassDepthAtt;

            vkCmdBeginRendering(vkCmd, &prepassInfo);

            VkViewport viewport{ 0.0f, 0.0f, static_cast<f32>(vpW), static_cast<f32>(vpH), 0.0f, 1.0f };
            VkRect2D scissor{ {0, 0}, {vpW, vpH} };
            vkCmdSetViewport(vkCmd, 0, 1, &viewport);
            vkCmdSetScissor(vkCmd, 0, 1, &scissor);

            m_impl->RefreshOwnedBindlessTextureSlotsForCurrentLayouts();
            m_impl->bindless.Bind(vkCmd, m_currentFrame);

            if (m_impl->skybox.enabled && m_impl->skyboxPipeline.pipeline != VK_NULL_HANDLE)
            {
                vkCmdBindPipeline(vkCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_impl->skyboxPipeline.pipeline);
                const BindlessPushConstants skyPc{ 0u, 0u };
                vkCmdPushConstants(
                    vkCmd,
                    m_impl->bindless.PipelineLayout(),
                    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                    0,
                    sizeof(BindlessPushConstants),
                    &skyPc);
                vkCmdDraw(vkCmd, 3, 1, 0, 0);
            }

            VkPipeline currentScenePipeline = VK_NULL_HANDLE;
            u32 currentBoundMeshCacheIndex = kInvalidIndex;

            for (u32 commandIndex = 0; commandIndex < m_impl->sceneIndirectCommandCount;)
            {
                const u32 drawIndex = m_impl->sceneIndirectCommandFirstDraw[commandIndex];
                const auto& draw = m_impl->sceneDrawQueue[drawIndex];
                if (draw.debugDrawMode == static_cast<u32>(BindlessMeshDrawDesc::DebugDrawMode::Wireframe))
                {
                    ++commandIndex;
                    continue;
                }
                const bool isTransparentOrTranslucent = (draw.alphaType == 2u) || (draw.materialType == 2u);
                if (isTransparentOrTranslucent)
                {
                    ++commandIndex;
                    continue;
                }
                GEN_ASSERT(draw.meshCacheIndex < m_impl->sceneMeshCacheCount,
                    "Invalid mesh cache index");
                const auto& mesh = m_impl->sceneMeshCache[draw.meshCacheIndex];
                if (!mesh.valid) { ++commandIndex; continue; }

                const bool useSkinnedPipeline = draw.enableSkinning && mesh.vertexStride >= kSkinnedVertexStride;
                const bool useTerrainPipeline = draw.useTerrainPipeline && !useSkinnedPipeline;
                const CachedPipeline* selectedPipeline = useTerrainPipeline
                    ? &m_impl->terrainPipeline
                    : (useSkinnedPipeline ? &m_impl->bindlessSkinnedPipeline : &m_impl->bindlessPipeline);
                if (!useSkinnedPipeline && mesh.vertexStride != kBindlessVertexStride)
                {
                    const Impl::StridePipelineEntry* variants = useTerrainPipeline
                        ? m_impl->terrainStridePipelines
                        : m_impl->bindlessStridePipelines;
                    const u32 variantCount = useTerrainPipeline
                        ? m_impl->terrainStridePipelineCount
                        : m_impl->bindlessStridePipelineCount;
                    for (u32 i = 0; i < variantCount; ++i)
                    {
                        const auto& variant = variants[i];
                        if (variant.valid && variant.vertexStride == mesh.vertexStride)
                        {
                            selectedPipeline = &variant.pipeline;
                            break;
                        }
                    }
                }

                if (selectedPipeline->pipeline != currentScenePipeline)
                {
                    vkCmdBindPipeline(
                        vkCmd,
                        VK_PIPELINE_BIND_POINT_GRAPHICS,
                        selectedPipeline->pipeline);
                    currentScenePipeline = selectedPipeline->pipeline;
                }

                const u32 runStart = commandIndex;
                u32 runEnd = commandIndex + 1;
                while (runEnd < m_impl->sceneIndirectCommandCount)
                {
                    const auto& nextDraw = m_impl->sceneDrawQueue[m_impl->sceneIndirectCommandFirstDraw[runEnd]];
                    if (!canShareIndirectGroup(draw, nextDraw))
                    {
                        break;
                    }
                    ++runEnd;
                }

                BindlessPushConstants pc{ 0u, 0u };
                vkCmdPushConstants(
                    vkCmd,
                    m_impl->bindless.PipelineLayout(),
                    VK_SHADER_STAGE_VERTEX_BIT |
                        VK_SHADER_STAGE_FRAGMENT_BIT,
                    0, sizeof(BindlessPushConstants), &pc);

                if (draw.meshCacheIndex != currentBoundMeshCacheIndex)
                {
                    VkBuffer vertBuffer = mesh.vertexBuffer.buffer;
                    VkDeviceSize vertOffset = 0;
                    vkCmdBindVertexBuffers(
                        vkCmd, 0, 1, &vertBuffer, &vertOffset);
                    vkCmdBindIndexBuffer(vkCmd, mesh.indexBuffer.buffer,
                        0, VK_INDEX_TYPE_UINT32);
                    currentBoundMeshCacheIndex = draw.meshCacheIndex;
                }

                m_impl->RecordSceneDrawCommand(runEnd - runStart);
                if (draw.useTerrainPipeline)
                {
                    GPU_SCOPED_TIMER(vkCmd, "Terrain main pass");
                    GPU_SCOPED_TIMER(vkCmd, "Terrain material sampling");
                    vkCmdDrawIndexedIndirect(
                        vkCmd,
                        frameIndirect.buffer,
                        static_cast<VkDeviceSize>(runStart) * sizeof(VkDrawIndexedIndirectCommand),
                        runEnd - runStart,
                        sizeof(VkDrawIndexedIndirectCommand));
                }
                else
                {
                    if (draw.isFoliage)
                    {
                        GPU_SCOPED_TIMER(vkCmd, "Foliage main pass");
                        if (draw.grassRenderEnabled)
                        {
                            GPU_SCOPED_TIMER(vkCmd, "Grass main pass");
                            vkCmdDrawIndexedIndirect(
                                vkCmd,
                                frameIndirect.buffer,
                                static_cast<VkDeviceSize>(runStart) * sizeof(VkDrawIndexedIndirectCommand),
                                runEnd - runStart,
                                sizeof(VkDrawIndexedIndirectCommand));
                        }
                        else
                        {
                            GPU_SCOPED_TIMER(vkCmd, "Tree main pass");
                            vkCmdDrawIndexedIndirect(
                                vkCmd,
                                frameIndirect.buffer,
                                static_cast<VkDeviceSize>(runStart) * sizeof(VkDrawIndexedIndirectCommand),
                                runEnd - runStart,
                                sizeof(VkDrawIndexedIndirectCommand));
                        }
                    }
                    else
                    {
                        vkCmdDrawIndexedIndirect(
                            vkCmd,
                            frameIndirect.buffer,
                            static_cast<VkDeviceSize>(runStart) * sizeof(VkDrawIndexedIndirectCommand),
                            runEnd - runStart,
                            sizeof(VkDrawIndexedIndirectCommand));
                    }
                }
                commandIndex = runEnd;
            }

            VkDescriptorSet lastGrassMaterialDescriptor = VK_NULL_HANDLE;
            VkDescriptorSet lastGrassBindlessDescriptor = VK_NULL_HANDLE;
            VkBuffer lastGrassVertexBuffer = VK_NULL_HANDLE;
            VkBuffer lastGrassIndexBuffer = VK_NULL_HANDLE;
            VkBuffer lastGrassInstanceBuffer = VK_NULL_HANDLE;

            auto recordProceduralGrassCompute = [&](Impl::GrassRenderBatch& batch)
            {
                if (!batch.gpuProcedural || batch.gpuGenerationRecordedThisFrame)
                {
                    return;
                }

                if (m_impl->proceduralGrassComputePipeline == VK_NULL_HANDLE
                    || m_impl->proceduralGrassComputePipelineLayout == VK_NULL_HANDLE
                    || batch.gpuComputeSet == VK_NULL_HANDLE
                    || batch.gpuTileDispatchBuffer.buffer == VK_NULL_HANDLE
                    || batch.gpuTypeBuffer.buffer == VK_NULL_HANDLE
                    || batch.gpuCounterBuffer.buffer == VK_NULL_HANDLE
                    || batch.gpuIndirectBuffer.buffer == VK_NULL_HANDLE
                    || batch.instanceBuffer.buffer == VK_NULL_HANDLE)
                {
                    return;
                }

                if (batch.gpuCounterBuffer.mappedData != nullptr)
                {
                    const u32 drawCount = static_cast<u32>(batch.gpuPayload.dispatchChunks.size());
                    const size_t counterBytes =
                        sizeof(ProceduralGrassComputeCounterGPU)
                        + sizeof(ProceduralGrassComputeChunkCounterGPU) * static_cast<size_t>(std::max(drawCount, 1u));
                    std::memset(batch.gpuCounterBuffer.mappedData, 0, counterBytes);
                    auto* counterReset = static_cast<ProceduralGrassComputeCounterGPU*>(batch.gpuCounterBuffer.mappedData);
                    counterReset->chunkCount = drawCount;
                }
                if (batch.gpuIndirectBuffer.mappedData != nullptr)
                {
                    auto* commandReset = static_cast<VkDrawIndexedIndirectCommand*>(batch.gpuIndirectBuffer.mappedData);
                    const u32 drawCount = static_cast<u32>(batch.gpuPayload.dispatchChunks.size());
                    for (u32 drawIndex = 0u; drawIndex < std::max(drawCount, 1u); ++drawIndex)
                    {
                        VkDrawIndexedIndirectCommand cmdReset{};
                        cmdReset.indexCount = batch.indexCount;
                        cmdReset.instanceCount = 0u;
                        cmdReset.firstIndex = batch.firstIndex;
                        cmdReset.vertexOffset = batch.vertexOffset;
                        cmdReset.firstInstance = (drawIndex < drawCount)
                            ? batch.gpuPayload.dispatchChunks[drawIndex].chunkInstanceBaseOffset
                            : 0u;
                        commandReset[drawIndex] = cmdReset;
                    }
                }

                VkBufferMemoryBarrier2 preBarriers[4]{};
                auto fillPreBarrier = [](VkBufferMemoryBarrier2& barrier, VkBuffer buffer)
                {
                    barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
                    barrier.srcStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
                    barrier.srcAccessMask = VK_ACCESS_2_HOST_WRITE_BIT;
                    barrier.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
                    barrier.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
                    barrier.buffer = buffer;
                    barrier.offset = 0;
                    barrier.size = VK_WHOLE_SIZE;
                };
                fillPreBarrier(preBarriers[0], batch.gpuTileDispatchBuffer.buffer);
                fillPreBarrier(preBarriers[1], batch.gpuTypeBuffer.buffer);
                fillPreBarrier(preBarriers[2], batch.gpuCounterBuffer.buffer);
                fillPreBarrier(preBarriers[3], batch.gpuIndirectBuffer.buffer);

                VkDependencyInfo preDep{};
                preDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
                preDep.bufferMemoryBarrierCount = 4u;
                preDep.pBufferMemoryBarriers = preBarriers;
                vkCmdPipelineBarrier2(vkCmd, &preDep);

                vkCmdBindPipeline(vkCmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_impl->proceduralGrassComputePipeline);
                vkCmdBindDescriptorSets(
                    vkCmd,
                    VK_PIPELINE_BIND_POINT_COMPUTE,
                    m_impl->proceduralGrassComputePipelineLayout,
                    0,
                    1,
                    &batch.gpuComputeSet,
                    0,
                    nullptr);

                ProceduralGrassComputePushConstants pc{};
                std::memcpy(pc.terrainWorld, batch.gpuPayload.terrainWorld.Data(), sizeof(pc.terrainWorld));
                pc.terrainWidth = batch.gpuPayload.terrainWidth;
                pc.terrainLength = batch.gpuPayload.terrainLength;
                pc.terrainMaxHeight = batch.gpuPayload.terrainMaxHeight;
                pc.chunkCount = static_cast<u32>(batch.gpuPayload.dispatchChunks.size());
                pc.maxGeneratedInstances = std::max(batch.gpuPayload.maxGeneratedInstances, 1u);
                pc.terrainHeightTextureIndex = batch.gpuPayload.terrainHeightTextureIndex;
                pc.terrainWeightTextureIndex = batch.gpuPayload.terrainWeightTextureIndex;
                pc.cameraLocalX = batch.gpuPayload.cameraLocalX;
                pc.cameraLocalZ = batch.gpuPayload.cameraLocalZ;
                pc.fadeDistance = std::max(batch.gpuPayload.fadeDistance, 0.0f);
                pc.lodStartDistance = std::max(batch.gpuPayload.lodStartDistance, 0.0f);
                pc.lodEndDistance = std::max(batch.gpuPayload.lodEndDistance, pc.lodStartDistance);

                vkCmdPushConstants(
                    vkCmd,
                    m_impl->proceduralGrassComputePipelineLayout,
                    VK_SHADER_STAGE_COMPUTE_BIT,
                    0,
                    sizeof(pc),
                    &pc);

                u32 maxCandidateCount = 1u;
                for (const ProceduralGrassChunkDispatchGPU& dispatchChunk : batch.gpuPayload.dispatchChunks)
                {
                    const u32 cellsPerChunk = std::max(dispatchChunk.cellsPerChunk, 1u);
                    const u32 candidatesPerAxis = std::max(dispatchChunk.candidatesPerAxis, 1u);
                    const u32 candidateCount = cellsPerChunk * cellsPerChunk * candidatesPerAxis * candidatesPerAxis;
                    maxCandidateCount = std::max(maxCandidateCount, candidateCount);
                }
                const u32 groupX = (std::max(pc.chunkCount, 1u) + 7u) / 8u;
                const u32 groupY = (maxCandidateCount + 7u) / 8u;
                vkCmdDispatch(vkCmd, groupX, groupY, 1u);

                VkBufferMemoryBarrier2 postBarriers[3]{};
                auto fillPostBarrier = [](VkBufferMemoryBarrier2& barrier, VkBuffer buffer)
                {
                    barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
                    barrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
                    barrier.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
                    barrier.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT;
                    barrier.dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT;
                    barrier.buffer = buffer;
                    barrier.offset = 0;
                    barrier.size = VK_WHOLE_SIZE;
                };
                fillPostBarrier(postBarriers[0], batch.instanceBuffer.buffer);
                fillPostBarrier(postBarriers[1], batch.gpuCounterBuffer.buffer);
                fillPostBarrier(postBarriers[2], batch.gpuIndirectBuffer.buffer);

                VkDependencyInfo postDep{};
                postDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
                postDep.bufferMemoryBarrierCount = 3u;
                postDep.pBufferMemoryBarriers = postBarriers;
                vkCmdPipelineBarrier2(vkCmd, &postDep);

                batch.gpuGenerationRecordedThisFrame = true;
            };

            for (Impl::GrassRenderBatch* batch : m_impl->submittedGrassBatchList)
            {
                if (batch == nullptr)
                {
                    continue;
                }

                if (!HasLiveGrassSubmissionPayload(*batch))
                {
                    continue;
                }

                if (batch->gpuProcedural && !HasProceduralGrassDrawResources(*batch))
                {
                    continue;
                }

                const auto& draw = batch->templateDraw;
                const bool isTransparentOrTranslucent = (draw.alphaType == 2u) || (draw.materialType == 2u);
                if (isTransparentOrTranslucent)
                {
                    continue;
                }

                const auto& resolved = batch->resolvedState;
                if (resolved.pipeline == VK_NULL_HANDLE
                    || resolved.pipelineLayout == VK_NULL_HANDLE
                    || resolved.vertexBuffer == VK_NULL_HANDLE
                    || resolved.indexBuffer == VK_NULL_HANDLE)
                {
                    continue;
                }

                if (resolved.pipeline != currentScenePipeline)
                {
                    ZoneScopedN("GrassBindPipeline");
                    vkCmdBindPipeline(vkCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, resolved.pipeline);
                    currentScenePipeline = resolved.pipeline;
                }

                if (resolved.materialDescriptorSet != lastGrassMaterialDescriptor
                    || resolved.bindlessDescriptorSet != lastGrassBindlessDescriptor)
                {
                    ZoneScopedN("GrassBindDescriptors");
                    VkDescriptorSet sets[2] = { resolved.materialDescriptorSet, resolved.bindlessDescriptorSet };
                    vkCmdBindDescriptorSets(
                        vkCmd,
                        VK_PIPELINE_BIND_POINT_GRAPHICS,
                        resolved.pipelineLayout,
                        0,
                        2,
                        sets,
                        0,
                        nullptr);
                    lastGrassMaterialDescriptor = resolved.materialDescriptorSet;
                    lastGrassBindlessDescriptor = resolved.bindlessDescriptorSet;
                }

                const BindlessPushConstants pc{ batch->firstDrawIndex, batch->firstDrawIndex };
                vkCmdPushConstants(
                    vkCmd,
                    resolved.pipelineLayout,
                    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                    0,
                    sizeof(BindlessPushConstants),
                    &pc);

                if (resolved.vertexBuffer != lastGrassVertexBuffer)
                {
                    ZoneScopedN("GrassBindMeshBuffers");
                    vkCmdBindVertexBuffers(vkCmd, 0, 1, &resolved.vertexBuffer, &resolved.vertexOffset);
                    lastGrassVertexBuffer = resolved.vertexBuffer;
                }
                if (resolved.indexBuffer != lastGrassIndexBuffer)
                {
                    ZoneScopedN("GrassBindMeshBuffers");
                    vkCmdBindIndexBuffer(vkCmd, resolved.indexBuffer, 0, VK_INDEX_TYPE_UINT32);
                    lastGrassIndexBuffer = resolved.indexBuffer;
                }
                if (resolved.instanceBuffer != VK_NULL_HANDLE && resolved.instanceBuffer != lastGrassInstanceBuffer)
                {
                    ZoneScopedN("GrassBindInstanceBuffers");
                    vkCmdBindVertexBuffers(vkCmd, 1, 1, &resolved.instanceBuffer, &resolved.instanceOffset);
                    lastGrassInstanceBuffer = resolved.instanceBuffer;
                }

                recordProceduralGrassCompute(*batch);

                m_impl->RecordSceneDrawCommand(batch->gpuProcedural ? std::max(batch->gpuIndirectDrawCount, 1u) : batch->instanceCount);
                GPU_SCOPED_TIMER(vkCmd, "Grass main pass");
                {
                    ZoneScopedN("GrassDrawCalls");
                    if (batch->gpuProcedural)
                    {
                        vkCmdDrawIndexedIndirect(
                            vkCmd,
                            batch->gpuIndirectBuffer.buffer,
                            0,
                            std::max(batch->gpuIndirectDrawCount, 1u),
                            sizeof(VkDrawIndexedIndirectCommand));
                    }
                    else
                    {
                        vkCmdDrawIndexed(
                            vkCmd,
                            resolved.indexCount,
                            resolved.instanceCount,
                            resolved.firstIndex,
                            resolved.vertexOffsetIndex,
                            0);
                    }
                }
            }

            vkCmdEndRendering(vkCmd);
            m_impl->viewportColorLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            m_impl->viewportDepthLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            usedCurrentDepthPrepassForRT = true;
        }

        Runtime::ProfilerManager& profiler = Runtime::ProfilerManager::Get();
        if (profiler.HasFrameData())
        {
            const Runtime::FrameProfileData& frame = profiler.GetLatestFrameData();
            const f32 previousRayShadowMs = FindGpuSampleMs(frame, "Ray shadow pass");

            if (!m_impl->rtShadowStressMode && previousRayShadowMs >= kRTRayShadowStressEnableMs)
            {
                m_impl->rtShadowStressMode = true;
            }
            else if (m_impl->rtShadowStressMode && previousRayShadowMs <= kRTRayShadowStressDisableMs)
            {
                m_impl->rtShadowStressMode = false;
            }
        }

        const bool heavyScene = m_impl->dynamicShadowDistanceScaling &&
            (m_impl->sceneDrawCount >= kRTHeavySceneDrawThreshold);
        f32 dynamicShadowDistance = m_impl->shadowDistance;

        if (heavyScene)
        {
            dynamicShadowDistance *= kRTHeavySceneShadowDistanceScale;
        }

        if (m_impl->dynamicShadowDistanceScaling && m_impl->rtShadowStressMode)
        {
            dynamicShadowDistance *= kRTStressShadowDistanceScale;
        }

        dynamicShadowDistance = std::max(dynamicShadowDistance, 5.0f);

        // Checkerboard introduces view-locked stale pixels during camera motion.
        // Keep it only as an explicit stress-mode fallback.
        const bool dynamicCheckerboard = m_impl->rtShadowStressMode;

        const RTShadowConfig& currentConfig = m_impl->rtShadows.Config();
        const bool configNeedsUpdate =
            (currentConfig.checkerboard != dynamicCheckerboard) ||
            (std::fabs(currentConfig.shadowDistance - dynamicShadowDistance) > 0.01f) ||
            (std::fabs(currentConfig.maxRayDistance - dynamicShadowDistance) > 0.01f);

        if (configNeedsUpdate)
        {
            RTShadowConfig updatedConfig = currentConfig;
            updatedConfig.checkerboard   = dynamicCheckerboard;
            updatedConfig.shadowDistance = dynamicShadowDistance;
            updatedConfig.maxRayDistance = dynamicShadowDistance;
            m_impl->rtShadows.SetConfig(updatedConfig);
        }

        // Feed camera + light data to RT shadow system
        m_impl->rtShadows.SetLightDirection(m_impl->lightDirection);

        // Use the previous frame's inverse view-projection for world-space
        // reconstruction.  The depth buffer read by the RT shadow compute shader
        // was rendered with the *previous* frame's camera, so the inverse VP must
        // match to avoid reconstructing incorrect world positions when the camera
        // moves — which was the root cause of angle-dependent shadow inversion.
        const Mat4x4& rtDispatchViewProj = usedCurrentDepthPrepassForRT
            ? m_impl->viewProjection
            : m_impl->rtShadowSampleViewProj;
        Mat4x4 invViewProj = rtDispatchViewProj.Inverse();
        m_impl->rtShadows.SetCameraData(invViewProj);
        // Reproject history to the matrix that produced this frame's RT sample.
        // This keeps denoiser history aligned when the editor path uses a
        // current-frame depth prepass for RT dispatch.
        Mat4x4 temporalReprojection =
            m_impl->rtShadowPrevSampleViewProj * rtDispatchViewProj.Inverse();
        m_impl->shadowDenoiser.SetReprojectionMatrix(temporalReprojection.Data());

        {
            CPU_SCOPED_TIMER("TLAS Build");
            GPU_SCOPED_TIMER(vkCmd, "TLAS build");
            TracyVkZone(m_impl->tracyVkCtx, vkCmd, "TLAS build");

            // Build TLAS from submitted scene draws
            m_impl->accelStructure.BeginFrame(m_currentFrame);
            u32 newBlasBuiltThisFrame = 0;
            bool warnedBlasBuildBudget = false;
            bool warnedBlasCapacity = false;
            constexpr u32 kMaxNewBlasBuildsPerFrame = 32;
            for (u32 i = 0; i < m_impl->sceneDrawCount; ++i)
            {
                const auto& draw = m_impl->sceneDrawQueue[i];
                if (!draw.castShadows)
                {
                    continue;
                }
                const auto& mesh = m_impl->sceneMeshCache[draw.meshCacheIndex];
                if (!mesh.valid || mesh.meshKey == 0) { continue; }

                const u64 subMeshBlasKey = BuildSubMeshBlasKey(
                    mesh.meshKey,
                    draw.indexOffset,
                    draw.indexCount);

                if (m_impl->accelStructure.FindBLAS(subMeshBlasKey) == nullptr)
                {
                    if (newBlasBuiltThisFrame >= kMaxNewBlasBuildsPerFrame)
                    {
                        if (!warnedBlasBuildBudget)
                        {
                            warnedBlasBuildBudget = true;
                            GEN_LOG_WARN(Core::Log::Category::Renderer,
                                "[RTShadow] BLAS build budget reached (%u/frame); deferring remaining BLAS builds",
                                kMaxNewBlasBuildsPerFrame);
                        }
                        continue;
                    }

                    const bool blasBuilt = m_impl->accelStructure.BuildBLAS(
                        vkCmd,
                        subMeshBlasKey,
                        mesh.vertexBuffer.buffer,
                        mesh.vertexStride,
                        mesh.vertexCount,
                        mesh.indexBuffer.buffer,
                        draw.indexOffset,
                        draw.indexCount,
                        false);

                    if (!blasBuilt)
                    {
                        if (m_impl->accelStructure.BLASCount() >= kMaxBLAS)
                        {
                            if (!warnedBlasCapacity)
                            {
                                warnedBlasCapacity = true;
                                GEN_LOG_WARN(Core::Log::Category::Renderer,
                                    "[RTShadow] BLAS capacity reached (%u); skipping RT shadows for additional unique submeshes this frame",
                                    kMaxBLAS);
                            }
                            continue;
                        }

                        GEN_LOG_WARN(Core::Log::Category::Renderer,
                            "[RTShadow] Failed to build BLAS for meshKey=%llu indexOffset=%u indexCount=%u",
                            mesh.meshKey,
                            draw.indexOffset,
                            draw.indexCount);
                        continue;
                    }

                    ++newBlasBuiltThisFrame;
                }

                RTShadowDrawMetadata& drawMeta = m_impl->rtShadowDrawMetadata[i];
                drawMeta = {};
                drawMeta.vertexStride = mesh.vertexStride;
                drawMeta.indexOffset = draw.indexOffset;
                drawMeta.alphaType = draw.alphaType;
                drawMeta.alphaCutoff = draw.alphaCutoff;
                drawMeta.albedoTextureIndex = draw.textureIndex;
                drawMeta.uvOffsetBytes = 24u;
                drawMeta.baseColorAlpha = draw.baseColor.w;
                drawMeta.tangentOffsetBytes =
                    (mesh.vertexStride >= kBindlessVertexStride) ? 44u : 0u;
                drawMeta.windEnabled =
                    (m_impl->sceneGpuTransforms[i].windEnabled >= 0.5f) ? 1u : 0u;
                drawMeta.materialWindEnabled = draw.windEnabled ? 1u : 0u;
                drawMeta.windDistributionType = draw.windDistributionType;
                drawMeta.windAmplitude = draw.windAmplitude;
                drawMeta.windFrequency = draw.windFrequency;
                drawMeta.windStiffness = draw.windStiffness;
                drawMeta.windGustStrength = draw.windGustStrength;
                drawMeta.windPhase = m_impl->sceneGpuTransforms[i].windPhase;
                drawMeta.windStrength = m_impl->sceneGpuTransforms[i].windStrength;
                drawMeta.windDirOffset = m_impl->sceneGpuTransforms[i].windDirOffset;
                drawMeta.windTime = m_impl->sceneGpuTransforms[i].windTime;
                drawMeta.windSpeed = m_impl->sceneGpuTransforms[i].windSpeed;
                drawMeta.windGlobalStrength = m_impl->sceneGpuTransforms[i].windGlobalStrength;
                drawMeta.windDirection[0] = m_impl->sceneGpuTransforms[i].windDirection[0];
                drawMeta.windDirection[1] = m_impl->sceneGpuTransforms[i].windDirection[1];
                drawMeta.reserved0 = 0.0f;

                VkBufferDeviceAddressInfo vbAddrInfo{};
                vbAddrInfo.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
                vbAddrInfo.buffer = mesh.vertexBuffer.buffer;
                drawMeta.vertexAddress = vkGetBufferDeviceAddress(m_impl->device.Device(), &vbAddrInfo);

                VkBufferDeviceAddressInfo ibAddrInfo{};
                ibAddrInfo.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
                ibAddrInfo.buffer = mesh.indexBuffer.buffer;
                drawMeta.indexAddress = vkGetBufferDeviceAddress(m_impl->device.Device(), &ibAddrInfo);

                // Add instance to TLAS with the mesh's model transform.
                // Keep RT shadow visibility camera-independent.
                TLASInstanceDesc inst{};
                inst.blasKey = subMeshBlasKey;
                inst.transform = draw.hasRayTracingModelOverride
                    ? draw.rayTracingModel
                    : draw.model;
                inst.customIndex = i;
                inst.mask = 0xFF;
                inst.castsShadow = true;

                const f32 cameraPos[3] =
                {
                    m_impl->cameraPosition.x,
                    m_impl->cameraPosition.y,
                    m_impl->cameraPosition.z,
                };

                const bool enableTlasDistanceCull =
                    m_impl->rtShadowFeatureToggles.enableShadowDistanceCulling;

                const f32* cameraPosPtr = enableTlasDistanceCull ? cameraPos : nullptr;
                const f32 tlasCullDistance = enableTlasDistanceCull ? dynamicShadowDistance : 0.0f;

                if (!m_impl->accelStructure.AddInstance(inst, cameraPosPtr, tlasCullDistance))
                {
                    GEN_LOG_WARN(Core::Log::Category::Renderer,
                        "[RTShadow] Failed to queue TLAS instance %u", i);
                    break;
                }
            }

            rtTlasInstances = m_impl->accelStructure.InstanceCount();
            m_impl->rtShadowDrawMetadataCount = m_impl->sceneDrawCount;
            m_impl->rtShadows.SetDrawMetadata(
                m_currentFrame,
                m_impl->rtShadowDrawMetadata,
                m_impl->rtShadowDrawMetadataCount);
        }

        const bool tlasBuilt = m_impl->accelStructure.BuildTLAS(vkCmd);
        if (!tlasBuilt)
        {
            m_impl->rtShadowValid = false;
           // GEN_LOG_WARN(Core::Log::Category::Renderer,
            //    "[RTShadow] TLAS build failed; skipping RT shadow dispatch for this frame");
        }
        else
        {
            m_impl->bindless.UpdateRTAccelerationStructure(
                m_currentFrame,
                m_impl->accelStructure.TLAS());

            if (m_impl->viewportDepthLayout != VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL)
            {
                m_impl->rtShadowValid = false;
            }
            else
            {
                // Transition depth to shader-read for RT shadow sampling
                VulkanMemory::TransitionImageLayout(
                    vkCmd, m_impl->viewportDepth.image,
                    m_impl->viewportDepthLayout,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                    VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                    VK_IMAGE_ASPECT_DEPTH_BIT);
                m_impl->viewportDepthLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

                // Dispatch RT shadow rays
                {
                    CPU_SCOPED_TIMER("RayShadows");
                    GPU_SCOPED_TIMER(vkCmd, "Ray shadow pass");
                    TracyVkZone(m_impl->tracyVkCtx, vkCmd, "Ray shadow pass");
                    m_impl->rtShadows.RecordDispatch(
                        vkCmd, m_impl->accelStructure,
                        m_impl->viewportDepth.image, m_impl->viewportDepth.view,
                        m_currentFrame);
                    rtRayQueriesPerFrame = m_impl->rtShadows.LastRayQueriesPerFrame();
                    rtShadowRaysPerFrame = m_impl->rtShadows.LastShadowRaysPerFrame();
                }

                const bool enableRTDenoiser =
                    m_impl->rtShadowFeatureToggles.enableSpatialFilter ||
                    m_impl->rtShadowFeatureToggles.enableTemporalAccumulation;

                if (m_impl->shadowDenoiser.IsReady() && enableRTDenoiser)
                {
                    const f32 cameraMotion = ComputeMatrixL1Delta(
                        m_impl->rtShadowSampleViewProj,
                        m_impl->viewProjection);
                    const bool highCameraMotion = cameraMotion > kRTShadowHistoryResetMotion;

                    ShadowDenoiserConfig denoiseConfig{};
                    denoiseConfig.spatialPasses = m_impl->rtShadowFeatureToggles.enableSpatialFilter
                        ? m_impl->rtCapability.SpatialDenoisePassCount()
                        : 0u;
                    denoiseConfig.temporalAlpha =
                        m_impl->rtShadowFeatureToggles.enableTemporalAccumulation
                            ? (highCameraMotion ? 0.35f : 0.10f)
                            : 1.0f;
                    denoiseConfig.depthThreshold = 0.004f;
                    denoiseConfig.spatialSigma = 0.90f;
                    denoiseConfig.depthSigma = 0.10f;
                    denoiseConfig.enabled = true;
                    m_impl->shadowDenoiser.SetConfig(denoiseConfig);

                    CPU_SCOPED_TIMER("ShadowDenoise");
                    GPU_SCOPED_TIMER(vkCmd, "Shadow denoise pass");
                    TracyVkZone(m_impl->tracyVkCtx, vkCmd, "Shadow denoise pass");
                    m_impl->shadowDenoiser.RecordDenoise(
                        vkCmd,
                        m_impl->rtShadows.ShadowMaskView(),
                        m_impl->viewportDepth.view,
                        m_currentFrame);
                }

                m_impl->rtShadowValid = true;

                // Transition depth back to attachment for the scene pass
                VulkanMemory::TransitionImageLayout(
                    vkCmd, m_impl->viewportDepth.image,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                    VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                    VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT,
                    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                    VK_IMAGE_ASPECT_DEPTH_BIT);
                m_impl->viewportDepthLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            }
        }
    }

    // Upload scene data after shadow passes so RT validity and enable flags
    // reflect the mask that will be sampled by this frame's lighting pass.
    sceneData.rtShadowParams[1] =
        (doRTShadows && m_impl->rtShadowValid &&
         m_impl->rtShadowTexIndex != kInvalidIndex && !m_impl->csmDebugEnabled)
            ? 1.0f
            : 0.0f;
    sceneData.deferredGBufferA[0] = m_impl->gbufferAlbedoAoTexIndex;
    sceneData.deferredGBufferA[1] = m_impl->gbufferNormalTexIndex;
    sceneData.deferredGBufferA[2] = m_impl->gbufferMetallicTexIndex;
    sceneData.deferredGBufferA[3] = m_impl->gbufferRoughnessTexIndex;
    sceneData.deferredGBufferB[0] = m_impl->gbufferEmissiveTexIndex;
    sceneData.deferredGBufferB[1] = m_impl->viewportDepthTexIndex;
    sceneData.deferredGBufferB[2] = m_impl->gbufferMaterialMetaTexIndex;
    sceneData.deferredGBufferB[3] = kInvalidIndex;
    const Mat4x4& rtLightingViewProj = usedCurrentDepthPrepassForRT
        ? m_impl->viewProjection
        : m_impl->rtShadowSampleViewProj;
    std::memcpy(sceneData.rtShadowViewProj, rtLightingViewProj.Data(), 64);
    m_impl->bindless.UpdateSceneData(m_currentFrame, sceneData);

    GpuTaaData taaData{};
    std::memcpy(taaData.currentViewProjJittered, rasterViewProj.Data(), 64);
    std::memcpy(taaData.currentViewProjUnjittered, currUnjitteredViewProj.Data(), 64);
    std::memcpy(taaData.previousViewProjUnjittered, prevUnjitteredViewProj.Data(), 64);
    taaData.jitterNdc[0] = currJitterNdcX;
    taaData.jitterNdc[1] = currJitterNdcY;
    taaData.jitterNdc[2] = prevJitterNdcX;
    taaData.jitterNdc[3] = prevJitterNdcY;
    m_impl->bindless.UpdateTaaData(m_currentFrame, taaData);

    m_impl->taaPrevUnjitteredViewProjection = currUnjitteredViewProj;
    m_impl->taaPrevJitterNdcX = currJitterNdcX;
    m_impl->taaPrevJitterNdcY = currJitterNdcY;
    m_impl->taaCameraStateValid = taaModeActive;

    // ── Main scene pass ────────────────────────────────────────────────────

    if (m_impl->offscreenEnabled && m_impl->viewportColor.image != VK_NULL_HANDLE)
    {
        VkCommandBuffer vkCmd = m_impl->commands.PrimaryCommandBuffer(m_currentFrame);
        const u32 vpW = m_impl->viewportWidth;
        const u32 vpH = m_impl->viewportHeight;

        // NOTE: This renderer path is currently a single forward+lighting pass.
        // Keep Tracy zones non-overlapping to avoid misleading duplicate timings.
        TracyVkZoneTransient(m_impl->tracyVkCtx, tracyGBufferSetupZone, vkCmd, "GBuffer setup", true);

        if (vpW == 0 || vpH == 0)
        {
            m_impl->rtShadowValid = false;
            return;
        }

        // Transition viewport color to color attachment
        VkImageMemoryBarrier2 colorBarrier{};
        colorBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        colorBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        colorBarrier.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        colorBarrier.oldLayout     = m_impl->viewportColorLayout;
        colorBarrier.newLayout     = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        colorBarrier.image         = m_impl->viewportColor.image;
        colorBarrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

        if (m_impl->viewportColorLayout == VK_IMAGE_LAYOUT_UNDEFINED)
        {
            colorBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_NONE;
            colorBarrier.srcAccessMask = VK_ACCESS_2_NONE;
        }
        else if (m_impl->viewportColorLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
        {
            colorBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            colorBarrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        }
        else
        {
            colorBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            colorBarrier.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        }

        VkImageMemoryBarrier2 depthBarrier{};
        depthBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        depthBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT;
        depthBarrier.dstAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        depthBarrier.oldLayout     = m_impl->viewportDepthLayout;
        depthBarrier.newLayout     = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        depthBarrier.image         = m_impl->viewportDepth.image;
        depthBarrier.subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 };

        if (m_impl->viewportDepthLayout == VK_IMAGE_LAYOUT_UNDEFINED)
        {
            depthBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_NONE;
            depthBarrier.srcAccessMask = VK_ACCESS_2_NONE;
        }
        else if (m_impl->viewportDepthLayout == VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL)
        {
            depthBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                                         VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
            depthBarrier.srcAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        }
        else
        {
            depthBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                                         VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            depthBarrier.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        }

        VkImageMemoryBarrier2 preBarriers[] = { colorBarrier, depthBarrier };
        VkDependencyInfo preDep{};
        preDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        preDep.imageMemoryBarrierCount = 2;
        preDep.pImageMemoryBarriers    = preBarriers;
        vkCmdPipelineBarrier2(vkCmd, &preDep);
        m_impl->viewportDepthLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;

        const bool selectionPickPassNeeded =
            (m_impl->selectionPickRequestPending ||
             m_impl->editorSelectionConfig.debugView == EditorSelectionDebugView::IdBuffer)
            && m_impl->selectionPickColor.image != VK_NULL_HANDLE;

        if (selectionPickPassNeeded)
        {
            VkImageMemoryBarrier2 selectionPickBarriers[2]{};

            selectionPickBarriers[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            selectionPickBarriers[0].dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            selectionPickBarriers[0].dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            selectionPickBarriers[0].oldLayout = m_impl->selectionPickColorLayout;
            selectionPickBarriers[0].newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            selectionPickBarriers[0].image = m_impl->selectionPickColor.image;
            selectionPickBarriers[0].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            if (m_impl->selectionPickColorLayout == VK_IMAGE_LAYOUT_UNDEFINED)
            {
                selectionPickBarriers[0].srcStageMask = VK_PIPELINE_STAGE_2_NONE;
                selectionPickBarriers[0].srcAccessMask = VK_ACCESS_2_NONE;
            }
            else
            {
                selectionPickBarriers[0].srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COPY_BIT;
                selectionPickBarriers[0].srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT;
            }

            selectionPickBarriers[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            selectionPickBarriers[1].dstStageMask = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT;
            selectionPickBarriers[1].dstAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
            selectionPickBarriers[1].oldLayout = m_impl->selectionPickDepthLayout;
            selectionPickBarriers[1].newLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            selectionPickBarriers[1].image = m_impl->selectionPickDepth.image;
            selectionPickBarriers[1].subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 };
            if (m_impl->selectionPickDepthLayout == VK_IMAGE_LAYOUT_UNDEFINED)
            {
                selectionPickBarriers[1].srcStageMask = VK_PIPELINE_STAGE_2_NONE;
                selectionPickBarriers[1].srcAccessMask = VK_ACCESS_2_NONE;
            }
            else
            {
                selectionPickBarriers[1].srcStageMask = VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
                selectionPickBarriers[1].srcAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
            }

            VkDependencyInfo selectionPickDep{};
            selectionPickDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            selectionPickDep.imageMemoryBarrierCount = 2;
            selectionPickDep.pImageMemoryBarriers = selectionPickBarriers;
            vkCmdPipelineBarrier2(vkCmd, &selectionPickDep);

            VkRenderingAttachmentInfo selectionPickColorAtt{};
            selectionPickColorAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            selectionPickColorAtt.imageView = m_impl->selectionPickColor.view;
            selectionPickColorAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            selectionPickColorAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            selectionPickColorAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            selectionPickColorAtt.clearValue.color = {{ 0.0f, 0.0f, 0.0f, 0.0f }};

            VkRenderingAttachmentInfo selectionPickDepthAtt{};
            selectionPickDepthAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            selectionPickDepthAtt.imageView = m_impl->selectionPickDepth.view;
            selectionPickDepthAtt.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            selectionPickDepthAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            selectionPickDepthAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            selectionPickDepthAtt.clearValue.depthStencil = { 0.0f, 0 };

            VkRenderingInfo selectionPickRenderInfo{};
            selectionPickRenderInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
            selectionPickRenderInfo.renderArea = { {0, 0}, {m_impl->selectionPickWidth, m_impl->selectionPickHeight} };
            selectionPickRenderInfo.layerCount = 1;
            selectionPickRenderInfo.colorAttachmentCount = 1;
            selectionPickRenderInfo.pColorAttachments = &selectionPickColorAtt;
            selectionPickRenderInfo.pDepthAttachment = &selectionPickDepthAtt;

            vkCmdBeginRendering(vkCmd, &selectionPickRenderInfo);

            VkViewport selectionViewport{
                0.0f,
                0.0f,
                static_cast<f32>(m_impl->selectionPickWidth),
                static_cast<f32>(m_impl->selectionPickHeight),
                0.0f,
                1.0f };
            VkRect2D selectionScissor{ {0, 0}, {m_impl->selectionPickWidth, m_impl->selectionPickHeight} };
            vkCmdSetViewport(vkCmd, 0, 1, &selectionViewport);
            vkCmdSetScissor(vkCmd, 0, 1, &selectionScissor);

            m_impl->RefreshOwnedBindlessTextureSlotsForCurrentLayouts();
            m_impl->bindless.Bind(vkCmd, m_currentFrame);

            VkPipeline currentSelectionPipeline = VK_NULL_HANDLE;
            u32 currentSelectionMesh = kInvalidIndex;

            for (u32 drawIndex = 0; drawIndex < m_impl->sceneDrawCount; ++drawIndex)
            {
                const auto& draw = m_impl->sceneDrawQueue[drawIndex];
                const auto& mesh = m_impl->sceneMeshCache[draw.meshCacheIndex];
                if (!mesh.valid || draw.editorSelectionObjectId == 0)
                {
                    continue;
                }

                const bool useSkinnedPipeline = draw.enableSkinning && mesh.vertexStride >= kSkinnedVertexStride;
                const CachedPipeline* selectedPipeline = useSkinnedPipeline ? &m_impl->selectionIdSkinnedPipeline : &m_impl->selectionIdPipeline;
                if (!useSkinnedPipeline && mesh.vertexStride != kBindlessVertexStride)
                {
                    for (u32 i = 0; i < m_impl->selectionIdStridePipelineCount; ++i)
                    {
                        const auto& variant = m_impl->selectionIdStridePipelines[i];
                        if (variant.valid && variant.vertexStride == mesh.vertexStride)
                        {
                            selectedPipeline = &variant.pipeline;
                            break;
                        }
                    }
                }

                if (selectedPipeline->pipeline != currentSelectionPipeline)
                {
                    vkCmdBindPipeline(vkCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, selectedPipeline->pipeline);
                    currentSelectionPipeline = selectedPipeline->pipeline;
                }

                BindlessPushConstants pc{ drawIndex, drawIndex };
                vkCmdPushConstants(
                    vkCmd,
                    m_impl->bindless.PipelineLayout(),
                    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                    0,
                    sizeof(BindlessPushConstants),
                    &pc);

                if (draw.meshCacheIndex != currentSelectionMesh)
                {
                    VkBuffer vertBuffer = mesh.vertexBuffer.buffer;
                    VkDeviceSize vertOffset = 0;
                    vkCmdBindVertexBuffers(vkCmd, 0, 1, &vertBuffer, &vertOffset);
                    vkCmdBindIndexBuffer(vkCmd, mesh.indexBuffer.buffer, 0, VK_INDEX_TYPE_UINT32);
                    currentSelectionMesh = draw.meshCacheIndex;
                }

                vkCmdDrawIndexed(vkCmd, draw.indexCount, 1, draw.indexOffset, 0, 0);
            }

            vkCmdEndRendering(vkCmd);
            m_impl->selectionPickColorLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            m_impl->selectionPickDepthLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        }

        VkViewport viewport{ 0.0f, 0.0f, static_cast<f32>(vpW), static_cast<f32>(vpH), 0.0f, 1.0f };
        VkRect2D scissor{ {0, 0}, {vpW, vpH} };
        Impl::DeferredGBufferPassContext gbufferPass{};
        m_impl->PrepareDeferredGBufferPass(vkCmd, vpW, vpH, gbufferPass);

        TracyVkCollect(m_impl->tracyVkCtx, vkCmd);
        {
            TracyVkZoneTransient(m_impl->tracyVkCtx, tracyGBufferPassZone, vkCmd, "GBuffer pass", true);
            GPU_SCOPED_TIMER(vkCmd, "GBuffer pass");

            vkCmdBeginRendering(vkCmd, &gbufferPass.renderInfo);
            vkCmdSetViewport(vkCmd, 0, 1, &viewport);
            vkCmdSetScissor(vkCmd, 0, 1, &scissor);
            m_impl->RefreshOwnedBindlessTextureSlotsForCurrentLayouts();
            m_impl->bindless.Bind(vkCmd, m_currentFrame);

            VkPipeline currentScenePipeline = VK_NULL_HANDLE;
            u32 currentBoundMeshCacheIndex = kInvalidIndex;

            for (u32 commandIndex = 0; commandIndex < m_impl->sceneIndirectCommandCount;)
            {
                const u32 drawIndex = m_impl->sceneIndirectCommandFirstDraw[commandIndex];
                const auto& draw = m_impl->sceneDrawQueue[drawIndex];
                if (draw.debugDrawMode == static_cast<u32>(BindlessMeshDrawDesc::DebugDrawMode::Wireframe))
                {
                    ++commandIndex;
                    continue;
                }
                const bool isTransparentOrTranslucent = (draw.alphaType == 2u) || (draw.materialType == 2u);
                if (isTransparentOrTranslucent)
                {
                    ++commandIndex;
                    continue;
                }
                GEN_ASSERT(draw.meshCacheIndex < m_impl->sceneMeshCacheCount,
                    "Invalid mesh cache index");
                const auto& mesh = m_impl->sceneMeshCache[draw.meshCacheIndex];
                if (!mesh.valid) { ++commandIndex; continue; }

                const bool useSkinnedPipeline = draw.enableSkinning && mesh.vertexStride >= kSkinnedVertexStride;
                const CachedPipeline* selectedPipeline = useSkinnedPipeline ? &m_impl->gbufferSkinnedPipeline : &m_impl->gbufferPipeline;
                if (!useSkinnedPipeline && mesh.vertexStride != kBindlessVertexStride)
                {
                    for (u32 i = 0; i < m_impl->gbufferStridePipelineCount; ++i)
                    {
                        const auto& variant = m_impl->gbufferStridePipelines[i];
                        if (variant.valid && variant.vertexStride == mesh.vertexStride)
                        {
                            selectedPipeline = &variant.pipeline;
                            break;
                        }
                    }
                }

                if (selectedPipeline->pipeline != currentScenePipeline)
                {
                    vkCmdBindPipeline(vkCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, selectedPipeline->pipeline);
                    currentScenePipeline = selectedPipeline->pipeline;
                }

                const u32 runStart = commandIndex;
                u32 runEnd = commandIndex + 1;
                while (runEnd < m_impl->sceneIndirectCommandCount)
                {
                    const auto& nextDraw = m_impl->sceneDrawQueue[m_impl->sceneIndirectCommandFirstDraw[runEnd]];
                    if (!canShareIndirectGroup(draw, nextDraw))
                    {
                        break;
                    }
                    ++runEnd;
                }

                BindlessPushConstants pc{ 0u, 0u };
                vkCmdPushConstants(
                    vkCmd,
                    m_impl->bindless.PipelineLayout(),
                    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                    0,
                    sizeof(BindlessPushConstants),
                    &pc);

                if (draw.meshCacheIndex != currentBoundMeshCacheIndex)
                {
                    VkBuffer vertBuffer = mesh.vertexBuffer.buffer;
                    VkDeviceSize vertOffset = 0;
                    vkCmdBindVertexBuffers(vkCmd, 0, 1, &vertBuffer, &vertOffset);
                    vkCmdBindIndexBuffer(vkCmd, mesh.indexBuffer.buffer, 0, VK_INDEX_TYPE_UINT32);
                    currentBoundMeshCacheIndex = draw.meshCacheIndex;
                }

                m_impl->RecordSceneDrawCommand(runEnd - runStart);
                if (draw.isFoliage)
                {
                    GPU_SCOPED_TIMER(vkCmd, "Foliage main pass");
                    if (draw.grassRenderEnabled)
                    {
                        GPU_SCOPED_TIMER(vkCmd, "Grass main pass");
                        vkCmdDrawIndexedIndirect(
                            vkCmd,
                            frameIndirect.buffer,
                            static_cast<VkDeviceSize>(runStart) * sizeof(VkDrawIndexedIndirectCommand),
                            runEnd - runStart,
                            sizeof(VkDrawIndexedIndirectCommand));
                    }
                    else
                    {
                        GPU_SCOPED_TIMER(vkCmd, "Tree main pass");
                        vkCmdDrawIndexedIndirect(
                            vkCmd,
                            frameIndirect.buffer,
                            static_cast<VkDeviceSize>(runStart) * sizeof(VkDrawIndexedIndirectCommand),
                            runEnd - runStart,
                            sizeof(VkDrawIndexedIndirectCommand));
                    }
                }
                else
                {
                    vkCmdDrawIndexedIndirect(
                        vkCmd,
                        frameIndirect.buffer,
                        static_cast<VkDeviceSize>(runStart) * sizeof(VkDrawIndexedIndirectCommand),
                        runEnd - runStart,
                        sizeof(VkDrawIndexedIndirectCommand));
                }
                commandIndex = runEnd;
            }

            VkDescriptorSet lastGrassMaterialDescriptor = VK_NULL_HANDLE;
            VkDescriptorSet lastGrassBindlessDescriptor = VK_NULL_HANDLE;
            VkBuffer lastGrassVertexBuffer = VK_NULL_HANDLE;
            VkBuffer lastGrassIndexBuffer = VK_NULL_HANDLE;
            VkBuffer lastGrassInstanceBuffer = VK_NULL_HANDLE;

            auto recordProceduralGrassCompute = [&](Impl::GrassRenderBatch& batch)
            {
                if (!batch.gpuProcedural || batch.gpuGenerationRecordedThisFrame)
                {
                    return;
                }

                if (m_impl->proceduralGrassComputePipeline == VK_NULL_HANDLE
                    || m_impl->proceduralGrassComputePipelineLayout == VK_NULL_HANDLE
                    || batch.gpuComputeSet == VK_NULL_HANDLE
                    || batch.gpuTileDispatchBuffer.buffer == VK_NULL_HANDLE
                    || batch.gpuTypeBuffer.buffer == VK_NULL_HANDLE
                    || batch.gpuCounterBuffer.buffer == VK_NULL_HANDLE
                    || batch.gpuIndirectBuffer.buffer == VK_NULL_HANDLE
                    || batch.instanceBuffer.buffer == VK_NULL_HANDLE)
                {
                    return;
                }

                if (batch.gpuCounterBuffer.mappedData != nullptr)
                {
                    const u32 drawCount = static_cast<u32>(batch.gpuPayload.dispatchChunks.size());
                    const size_t counterBytes =
                        sizeof(ProceduralGrassComputeCounterGPU)
                        + sizeof(ProceduralGrassComputeChunkCounterGPU) * static_cast<size_t>(std::max(drawCount, 1u));
                    std::memset(batch.gpuCounterBuffer.mappedData, 0, counterBytes);
                    auto* counterReset = static_cast<ProceduralGrassComputeCounterGPU*>(batch.gpuCounterBuffer.mappedData);
                    counterReset->chunkCount = drawCount;
                }
                if (batch.gpuIndirectBuffer.mappedData != nullptr)
                {
                    auto* commandReset = static_cast<VkDrawIndexedIndirectCommand*>(batch.gpuIndirectBuffer.mappedData);
                    const u32 drawCount = static_cast<u32>(batch.gpuPayload.dispatchChunks.size());
                    for (u32 drawIndex = 0u; drawIndex < std::max(drawCount, 1u); ++drawIndex)
                    {
                        VkDrawIndexedIndirectCommand cmdReset{};
                        cmdReset.indexCount = batch.indexCount;
                        cmdReset.instanceCount = 0u;
                        cmdReset.firstIndex = batch.firstIndex;
                        cmdReset.vertexOffset = batch.vertexOffset;
                        cmdReset.firstInstance = (drawIndex < drawCount)
                            ? batch.gpuPayload.dispatchChunks[drawIndex].chunkInstanceBaseOffset
                            : 0u;
                        commandReset[drawIndex] = cmdReset;
                    }
                }

                VkBufferMemoryBarrier2 preBarriers[4]{};
                auto fillPreBarrier = [](VkBufferMemoryBarrier2& barrier, VkBuffer buffer)
                {
                    barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
                    barrier.srcStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
                    barrier.srcAccessMask = VK_ACCESS_2_HOST_WRITE_BIT;
                    barrier.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
                    barrier.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
                    barrier.buffer = buffer;
                    barrier.offset = 0;
                    barrier.size = VK_WHOLE_SIZE;
                };
                fillPreBarrier(preBarriers[0], batch.gpuTileDispatchBuffer.buffer);
                fillPreBarrier(preBarriers[1], batch.gpuTypeBuffer.buffer);
                fillPreBarrier(preBarriers[2], batch.gpuCounterBuffer.buffer);
                fillPreBarrier(preBarriers[3], batch.gpuIndirectBuffer.buffer);

                VkDependencyInfo preDep{};
                preDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
                preDep.bufferMemoryBarrierCount = 4u;
                preDep.pBufferMemoryBarriers = preBarriers;
                vkCmdPipelineBarrier2(vkCmd, &preDep);

                vkCmdBindPipeline(vkCmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_impl->proceduralGrassComputePipeline);
                vkCmdBindDescriptorSets(
                    vkCmd,
                    VK_PIPELINE_BIND_POINT_COMPUTE,
                    m_impl->proceduralGrassComputePipelineLayout,
                    0,
                    1,
                    &batch.gpuComputeSet,
                    0,
                    nullptr);

                ProceduralGrassComputePushConstants pc{};
                std::memcpy(pc.terrainWorld, batch.gpuPayload.terrainWorld.Data(), sizeof(pc.terrainWorld));
                pc.terrainWidth = batch.gpuPayload.terrainWidth;
                pc.terrainLength = batch.gpuPayload.terrainLength;
                pc.terrainMaxHeight = batch.gpuPayload.terrainMaxHeight;
                pc.chunkCount = static_cast<u32>(batch.gpuPayload.dispatchChunks.size());
                pc.maxGeneratedInstances = std::max(batch.gpuPayload.maxGeneratedInstances, 1u);
                pc.terrainHeightTextureIndex = batch.gpuPayload.terrainHeightTextureIndex;
                pc.terrainWeightTextureIndex = batch.gpuPayload.terrainWeightTextureIndex;
                pc.cameraLocalX = batch.gpuPayload.cameraLocalX;
                pc.cameraLocalZ = batch.gpuPayload.cameraLocalZ;
                pc.fadeDistance = std::max(batch.gpuPayload.fadeDistance, 0.0f);
                pc.lodStartDistance = std::max(batch.gpuPayload.lodStartDistance, 0.0f);
                pc.lodEndDistance = std::max(batch.gpuPayload.lodEndDistance, pc.lodStartDistance);

                vkCmdPushConstants(
                    vkCmd,
                    m_impl->proceduralGrassComputePipelineLayout,
                    VK_SHADER_STAGE_COMPUTE_BIT,
                    0,
                    sizeof(pc),
                    &pc);

                u32 maxCandidateCount = 1u;
                for (const ProceduralGrassChunkDispatchGPU& dispatchChunk : batch.gpuPayload.dispatchChunks)
                {
                    const u32 cellsPerChunk = std::max(dispatchChunk.cellsPerChunk, 1u);
                    const u32 candidatesPerAxis = std::max(dispatchChunk.candidatesPerAxis, 1u);
                    const u32 candidateCount = cellsPerChunk * cellsPerChunk * candidatesPerAxis * candidatesPerAxis;
                    maxCandidateCount = std::max(maxCandidateCount, candidateCount);
                }
                const u32 groupX = (std::max(pc.chunkCount, 1u) + 7u) / 8u;
                const u32 groupY = (maxCandidateCount + 7u) / 8u;
                vkCmdDispatch(vkCmd, groupX, groupY, 1u);

                VkBufferMemoryBarrier2 postBarriers[3]{};
                auto fillPostBarrier = [](VkBufferMemoryBarrier2& barrier, VkBuffer buffer)
                {
                    barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
                    barrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
                    barrier.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
                    barrier.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT;
                    barrier.dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT;
                    barrier.buffer = buffer;
                    barrier.offset = 0;
                    barrier.size = VK_WHOLE_SIZE;
                };
                fillPostBarrier(postBarriers[0], batch.instanceBuffer.buffer);
                fillPostBarrier(postBarriers[1], batch.gpuCounterBuffer.buffer);
                fillPostBarrier(postBarriers[2], batch.gpuIndirectBuffer.buffer);

                VkDependencyInfo postDep{};
                postDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
                postDep.bufferMemoryBarrierCount = 3u;
                postDep.pBufferMemoryBarriers = postBarriers;
                vkCmdPipelineBarrier2(vkCmd, &postDep);

                batch.gpuGenerationRecordedThisFrame = true;
            };

            for (Impl::GrassRenderBatch* batch : m_impl->submittedGrassBatchList)
            {
                if (batch == nullptr)
                {
                    continue;
                }

                if (!HasLiveGrassSubmissionPayload(*batch))
                {
                    continue;
                }

                if (batch->gpuProcedural && !HasProceduralGrassDrawResources(*batch))
                {
                    continue;
                }

                const auto& draw = batch->templateDraw;
                const bool isTransparentOrTranslucent = (draw.alphaType == 2u) || (draw.materialType == 2u);
                if (isTransparentOrTranslucent)
                {
                    continue;
                }

                const auto& resolved = batch->resolvedState;
                if (resolved.gbufferPipeline == VK_NULL_HANDLE
                    || resolved.pipelineLayout == VK_NULL_HANDLE
                    || resolved.vertexBuffer == VK_NULL_HANDLE
                    || resolved.indexBuffer == VK_NULL_HANDLE)
                {
                    continue;
                }

                if (resolved.gbufferPipeline != currentScenePipeline)
                {
                    vkCmdBindPipeline(vkCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, resolved.gbufferPipeline);
                    currentScenePipeline = resolved.gbufferPipeline;
                }

                if (resolved.materialDescriptorSet != lastGrassMaterialDescriptor
                    || resolved.bindlessDescriptorSet != lastGrassBindlessDescriptor)
                {
                    VkDescriptorSet sets[2] = { resolved.materialDescriptorSet, resolved.bindlessDescriptorSet };
                    vkCmdBindDescriptorSets(
                        vkCmd,
                        VK_PIPELINE_BIND_POINT_GRAPHICS,
                        resolved.pipelineLayout,
                        0,
                        2,
                        sets,
                        0,
                        nullptr);
                    lastGrassMaterialDescriptor = resolved.materialDescriptorSet;
                    lastGrassBindlessDescriptor = resolved.bindlessDescriptorSet;
                }

                const BindlessPushConstants pc{ batch->firstDrawIndex, batch->firstDrawIndex };
                vkCmdPushConstants(
                    vkCmd,
                    resolved.pipelineLayout,
                    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                    0,
                    sizeof(BindlessPushConstants),
                    &pc);

                if (resolved.vertexBuffer != lastGrassVertexBuffer)
                {
                    vkCmdBindVertexBuffers(vkCmd, 0, 1, &resolved.vertexBuffer, &resolved.vertexOffset);
                    lastGrassVertexBuffer = resolved.vertexBuffer;
                }
                if (resolved.indexBuffer != lastGrassIndexBuffer)
                {
                    vkCmdBindIndexBuffer(vkCmd, resolved.indexBuffer, 0, VK_INDEX_TYPE_UINT32);
                    lastGrassIndexBuffer = resolved.indexBuffer;
                }
                if (resolved.instanceBuffer != VK_NULL_HANDLE && resolved.instanceBuffer != lastGrassInstanceBuffer)
                {
                    vkCmdBindVertexBuffers(vkCmd, 1, 1, &resolved.instanceBuffer, &resolved.instanceOffset);
                    lastGrassInstanceBuffer = resolved.instanceBuffer;
                }

                recordProceduralGrassCompute(*batch);

                m_impl->RecordSceneDrawCommand(batch->gpuProcedural ? std::max(batch->gpuIndirectDrawCount, 1u) : batch->instanceCount);
                GPU_SCOPED_TIMER(vkCmd, "Grass gbuffer pass");
                if (batch->gpuProcedural)
                {
                    vkCmdDrawIndexedIndirect(
                        vkCmd,
                        batch->gpuIndirectBuffer.buffer,
                        0,
                        std::max(batch->gpuIndirectDrawCount, 1u),
                        sizeof(VkDrawIndexedIndirectCommand));
                }
                else
                {
                    vkCmdDrawIndexed(
                        vkCmd,
                        resolved.indexCount,
                        resolved.instanceCount,
                        resolved.firstIndex,
                        resolved.vertexOffsetIndex,
                        0);
                }
            }

            vkCmdEndRendering(vkCmd);
        }
        m_impl->TransitionDeferredGBufferToLightingInputs(vkCmd, gbufferPass.msaaEnabled);
        if (gbufferPass.msaaEnabled)
        {
            m_impl->ResolveDeferredMsaaAttachments(vkCmd, vpW, vpH);
        }

        VulkanMemory::TransitionImageLayout(
            vkCmd,
            m_impl->viewportDepth.image,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
            VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT,
            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            VK_IMAGE_ASPECT_DEPTH_BIT);
        m_impl->viewportDepthLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;

        {
            // Draw skybox first so deferred lighting can alpha-blend only where geometry exists.
            VkRenderingAttachmentInfo skyboxColorAtt{};
            skyboxColorAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            skyboxColorAtt.imageView = m_impl->viewportColor.view;
            skyboxColorAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            skyboxColorAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            skyboxColorAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            skyboxColorAtt.clearValue.color = {{ 0.12f, 0.12f, 0.15f, 1.0f }};

            VkRenderingAttachmentInfo skyboxDepthAtt{};
            skyboxDepthAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            skyboxDepthAtt.imageView = m_impl->viewportDepth.view;
            skyboxDepthAtt.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            skyboxDepthAtt.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            skyboxDepthAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

            VkRenderingInfo skyboxRenderInfo{};
            skyboxRenderInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
            skyboxRenderInfo.renderArea = { {0, 0}, {vpW, vpH} };
            skyboxRenderInfo.layerCount = 1;
            skyboxRenderInfo.colorAttachmentCount = 1;
            skyboxRenderInfo.pColorAttachments = &skyboxColorAtt;
            skyboxRenderInfo.pDepthAttachment = &skyboxDepthAtt;

            vkCmdBeginRendering(vkCmd, &skyboxRenderInfo);
            vkCmdSetViewport(vkCmd, 0, 1, &viewport);
            vkCmdSetScissor(vkCmd, 0, 1, &scissor);
            m_impl->RefreshOwnedBindlessTextureSlotsForCurrentLayouts();
            m_impl->bindless.Bind(vkCmd, m_currentFrame);
            if (m_impl->skybox.enabled && m_impl->skyboxPipeline.pipeline != VK_NULL_HANDLE)
            {
                vkCmdBindPipeline(vkCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_impl->skyboxPipeline.pipeline);
                const BindlessPushConstants skyPc{ 0u, 0u };
                vkCmdPushConstants(
                    vkCmd,
                    m_impl->bindless.PipelineLayout(),
                    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                    0,
                    sizeof(BindlessPushConstants),
                    &skyPc);
                vkCmdDraw(vkCmd, 3, 1, 0, 0);
            }
            vkCmdEndRendering(vkCmd);
        }

        VulkanMemory::TransitionImageLayout(
            vkCmd,
            m_impl->viewportDepth.image,
            VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
            VK_IMAGE_ASPECT_DEPTH_BIT);
        m_impl->viewportDepthLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        {
            TracyVkZoneTransient(m_impl->tracyVkCtx, tracyLightingZone, vkCmd, "Lighting pass", true);
            GPU_SCOPED_TIMER(vkCmd, "Lighting pass");

            VkRenderingAttachmentInfo lightColorAtt{};
            lightColorAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            lightColorAtt.imageView = m_impl->viewportColor.view;
            lightColorAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            lightColorAtt.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            lightColorAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

            VkRenderingInfo lightRenderInfo{};
            lightRenderInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
            lightRenderInfo.renderArea = { {0, 0}, {vpW, vpH} };
            lightRenderInfo.layerCount = 1;
            lightRenderInfo.colorAttachmentCount = 1;
            lightRenderInfo.pColorAttachments = &lightColorAtt;

            vkCmdBeginRendering(vkCmd, &lightRenderInfo);
            vkCmdSetViewport(vkCmd, 0, 1, &viewport);
            vkCmdSetScissor(vkCmd, 0, 1, &scissor);
            vkCmdBindPipeline(vkCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_impl->deferredLightingPipeline.pipeline);
            m_impl->RefreshOwnedBindlessTextureSlotsForCurrentLayouts();
            m_impl->bindless.Bind(vkCmd, m_currentFrame);
            const BindlessPushConstants deferredPc{ 0u, 0u };
            vkCmdPushConstants(
                vkCmd,
                m_impl->bindless.PipelineLayout(),
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                0,
                sizeof(BindlessPushConstants),
                &deferredPc);
            vkCmdDraw(vkCmd, 3, 1, 0, 0);
            vkCmdEndRendering(vkCmd);
        }

        if (m_impl->viewportDepthLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
        {
            VulkanMemory::TransitionImageLayout(
                vkCmd,
                m_impl->viewportDepth.image,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT,
                VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                VK_IMAGE_ASPECT_DEPTH_BIT);
            m_impl->viewportDepthLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        }

        constexpr u32 kTranslucentMaterialType = static_cast<u32>(BindlessMeshDrawDesc::MaterialType::Translucent);
        bool hasRefractiveTranslucentDraws = false;
        for (u32 drawIndex = 0; drawIndex < m_impl->sceneDrawCount; ++drawIndex)
        {
            if (m_impl->sceneDrawQueue[drawIndex].materialType == kTranslucentMaterialType)
            {
                hasRefractiveTranslucentDraws = true;
                break;
            }
        }

        const bool canRunRefractionPass =
            hasRefractiveTranslucentDraws &&
            m_impl->refractionSceneColor.image != VK_NULL_HANDLE &&
            m_impl->refractionSceneColorTexIndex != kInvalidIndex &&
            m_impl->bindlessRefractionPipeline.pipeline != VK_NULL_HANDLE &&
            m_impl->bindlessRefractionSkinnedPipeline.pipeline != VK_NULL_HANDLE;

        if (canRunRefractionPass)
        {
            if (m_impl->viewportColorLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
            {
                VulkanMemory::TransitionImageLayout(
                    vkCmd,
                    m_impl->viewportColor.image,
                    VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                    VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                    VK_ACCESS_2_TRANSFER_READ_BIT,
                    VK_IMAGE_ASPECT_COLOR_BIT);
            }
            else if (m_impl->viewportColorLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            {
                VulkanMemory::TransitionImageLayout(
                    vkCmd,
                    m_impl->viewportColor.image,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                    VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                    VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                    VK_ACCESS_2_TRANSFER_READ_BIT,
                    VK_IMAGE_ASPECT_COLOR_BIT);
            }

            if (m_impl->refractionSceneColorLayout == VK_IMAGE_LAYOUT_UNDEFINED)
            {
                VulkanMemory::TransitionImageLayout(
                    vkCmd,
                    m_impl->refractionSceneColor.image,
                    VK_IMAGE_LAYOUT_UNDEFINED,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    VK_PIPELINE_STAGE_2_NONE,
                    0,
                    VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                    VK_ACCESS_2_TRANSFER_WRITE_BIT,
                    VK_IMAGE_ASPECT_COLOR_BIT);
            }
            else if (m_impl->refractionSceneColorLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            {
                VulkanMemory::TransitionImageLayout(
                    vkCmd,
                    m_impl->refractionSceneColor.image,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                    VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                    VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                    VK_ACCESS_2_TRANSFER_WRITE_BIT,
                    VK_IMAGE_ASPECT_COLOR_BIT);
            }

            VkImageCopy sceneSnapshotCopy{};
            sceneSnapshotCopy.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
            sceneSnapshotCopy.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
            sceneSnapshotCopy.extent = { vpW, vpH, 1 };

            vkCmdCopyImage(
                vkCmd,
                m_impl->viewportColor.image,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                m_impl->refractionSceneColor.image,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                1,
                &sceneSnapshotCopy);

            VulkanMemory::TransitionImageLayout(
                vkCmd,
                m_impl->refractionSceneColor.image,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                VK_IMAGE_ASPECT_COLOR_BIT);

            VulkanMemory::TransitionImageLayout(
                vkCmd,
                m_impl->viewportColor.image,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                VK_ACCESS_2_TRANSFER_READ_BIT,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                VK_IMAGE_ASPECT_COLOR_BIT);

            m_impl->refractionSceneColorLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            m_impl->viewportColorLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        }

        {
            TracyVkZoneTransient(m_impl->tracyVkCtx, tracyTransparentZone, vkCmd, "Transparent forward pass", true);
            GPU_SCOPED_TIMER(vkCmd, "Transparent forward pass");

            VkRenderingAttachmentInfo transparentColorAtt{};
            transparentColorAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            transparentColorAtt.imageView = m_impl->viewportColor.view;
            transparentColorAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            transparentColorAtt.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            transparentColorAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

            VkRenderingAttachmentInfo transparentDepthAtt{};
            transparentDepthAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            transparentDepthAtt.imageView = m_impl->viewportDepth.view;
            transparentDepthAtt.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            transparentDepthAtt.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            transparentDepthAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

            VkRenderingInfo transparentRenderInfo{};
            transparentRenderInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
            transparentRenderInfo.renderArea = { {0, 0}, {vpW, vpH} };
            transparentRenderInfo.layerCount = 1;
            transparentRenderInfo.colorAttachmentCount = 1;
            transparentRenderInfo.pColorAttachments = &transparentColorAtt;
            transparentRenderInfo.pDepthAttachment = &transparentDepthAtt;

            vkCmdBeginRendering(vkCmd, &transparentRenderInfo);
            vkCmdSetViewport(vkCmd, 0, 1, &viewport);
            vkCmdSetScissor(vkCmd, 0, 1, &scissor);
            m_impl->RefreshOwnedBindlessTextureSlotsForCurrentLayouts();
            m_impl->bindless.Bind(vkCmd, m_currentFrame);

            auto recordTransparentBucket = [&](bool useRefractionBucket)
            {
                VkPipeline currentTransparentPipeline = VK_NULL_HANDLE;
                u32 currentTransparentMesh = kInvalidIndex;

                for (u32 commandIndex = 0; commandIndex < m_impl->sceneIndirectCommandCount;)
                {
                    const u32 drawIndex = m_impl->sceneIndirectCommandFirstDraw[commandIndex];
                    const auto& draw = m_impl->sceneDrawQueue[drawIndex];
                    const bool isTransparentOrTranslucent = (draw.alphaType == 2u) || (draw.materialType == 2u);
                    const bool useRefraction = canRunRefractionPass && draw.materialType == kTranslucentMaterialType;
                    if (!isTransparentOrTranslucent || useRefraction != useRefractionBucket)
                    {
                        ++commandIndex;
                        continue;
                    }

                    GEN_ASSERT(draw.meshCacheIndex < m_impl->sceneMeshCacheCount,
                        "Invalid mesh cache index");
                    const auto& mesh = m_impl->sceneMeshCache[draw.meshCacheIndex];
                    if (!mesh.valid) { ++commandIndex; continue; }

                    const bool useSkinnedPipeline = draw.enableSkinning && mesh.vertexStride >= kSkinnedVertexStride;
                    const CachedPipeline* selectedPipeline = nullptr;
                    if (useRefraction)
                    {
                        selectedPipeline = useSkinnedPipeline
                            ? &m_impl->bindlessRefractionSkinnedPipeline
                            : &m_impl->bindlessRefractionPipeline;
                        if (!useSkinnedPipeline && mesh.vertexStride != kBindlessVertexStride)
                        {
                            for (u32 i = 0; i < m_impl->bindlessRefractionStridePipelineCount; ++i)
                            {
                                const auto& variant = m_impl->bindlessRefractionStridePipelines[i];
                                if (variant.valid && variant.vertexStride == mesh.vertexStride)
                                {
                                    selectedPipeline = &variant.pipeline;
                                    break;
                                }
                            }
                        }
                    }
                    else
                    {
                        selectedPipeline = useSkinnedPipeline
                            ? &m_impl->bindlessTransparentSkinnedPipeline
                            : &m_impl->bindlessTransparentPipeline;
                        if (!useSkinnedPipeline && mesh.vertexStride != kBindlessVertexStride)
                        {
                            for (u32 i = 0; i < m_impl->bindlessTransparentStridePipelineCount; ++i)
                            {
                                const auto& variant = m_impl->bindlessTransparentStridePipelines[i];
                                if (variant.valid && variant.vertexStride == mesh.vertexStride)
                                {
                                    selectedPipeline = &variant.pipeline;
                                    break;
                                }
                            }
                        }
                    }

                    if (selectedPipeline == nullptr)
                    {
                        ++commandIndex;
                        continue;
                    }

                    if (selectedPipeline->pipeline != currentTransparentPipeline)
                    {
                        vkCmdBindPipeline(vkCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, selectedPipeline->pipeline);
                        currentTransparentPipeline = selectedPipeline->pipeline;
                    }

                    const u32 runStart = commandIndex;
                    u32 runEnd = commandIndex + 1;
                    while (runEnd < m_impl->sceneIndirectCommandCount)
                    {
                        const auto& nextDraw = m_impl->sceneDrawQueue[m_impl->sceneIndirectCommandFirstDraw[runEnd]];
                        const bool nextTransparentOrTranslucent =
                            (nextDraw.alphaType == 2u) || (nextDraw.materialType == 2u);
                        const bool nextUseRefraction =
                            canRunRefractionPass && nextDraw.materialType == kTranslucentMaterialType;
                        if (!nextTransparentOrTranslucent ||
                            nextUseRefraction != useRefractionBucket ||
                            !canShareIndirectGroup(draw, nextDraw))
                        {
                            break;
                        }
                        ++runEnd;
                    }

                    BindlessPushConstants pc{ 0u, 0u };
                    pc.auxIndex0 = useRefraction ? m_impl->refractionSceneColorTexIndex : 0u;
                    vkCmdPushConstants(
                        vkCmd,
                        m_impl->bindless.PipelineLayout(),
                        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                        0,
                        sizeof(BindlessPushConstants),
                        &pc);

                    if (draw.meshCacheIndex != currentTransparentMesh)
                    {
                        VkBuffer vertBuffer = mesh.vertexBuffer.buffer;
                        VkDeviceSize vertOffset = 0;
                        vkCmdBindVertexBuffers(vkCmd, 0, 1, &vertBuffer, &vertOffset);
                        vkCmdBindIndexBuffer(vkCmd, mesh.indexBuffer.buffer, 0, VK_INDEX_TYPE_UINT32);
                        currentTransparentMesh = draw.meshCacheIndex;
                    }

                    m_impl->RecordSceneDrawCommand(runEnd - runStart);
                    if (draw.isFoliage)
                    {
                        GPU_SCOPED_TIMER(vkCmd, "Foliage main pass");
                        if (draw.grassRenderEnabled)
                        {
                            GPU_SCOPED_TIMER(vkCmd, "Grass main pass");
                            vkCmdDrawIndexedIndirect(
                                vkCmd,
                                frameIndirect.buffer,
                                static_cast<VkDeviceSize>(runStart) * sizeof(VkDrawIndexedIndirectCommand),
                                runEnd - runStart,
                                sizeof(VkDrawIndexedIndirectCommand));
                        }
                        else
                        {
                            GPU_SCOPED_TIMER(vkCmd, "Tree main pass");
                            vkCmdDrawIndexedIndirect(
                                vkCmd,
                                frameIndirect.buffer,
                                static_cast<VkDeviceSize>(runStart) * sizeof(VkDrawIndexedIndirectCommand),
                                runEnd - runStart,
                                sizeof(VkDrawIndexedIndirectCommand));
                        }
                    }
                    else
                    {
                        vkCmdDrawIndexedIndirect(
                            vkCmd,
                            frameIndirect.buffer,
                            static_cast<VkDeviceSize>(runStart) * sizeof(VkDrawIndexedIndirectCommand),
                            runEnd - runStart,
                            sizeof(VkDrawIndexedIndirectCommand));
                    }
                    commandIndex = runEnd;
                }
            };

            if (canRunRefractionPass)
            {
                recordTransparentBucket(true);
            }
            recordTransparentBucket(false);

            vkCmdEndRendering(vkCmd);
        }

            bool hasDebugWireDraws = false;
            for (u32 drawIndex = 0; drawIndex < m_impl->sceneDrawCount; ++drawIndex)
            {
                if (m_impl->sceneDrawQueue[drawIndex].debugDrawMode != static_cast<u32>(BindlessMeshDrawDesc::DebugDrawMode::None))
                {
                    hasDebugWireDraws = true;
                    break;
                }
            }

            if (hasDebugWireDraws && m_impl->bindlessWirePipeline.pipeline != VK_NULL_HANDLE)
            {
                VkRenderingAttachmentInfo wireColorAtt{};
                wireColorAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                wireColorAtt.imageView = m_impl->viewportColor.view;
                wireColorAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                wireColorAtt.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
                wireColorAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

                VkRenderingAttachmentInfo wireDepthAtt{};
                wireDepthAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                wireDepthAtt.imageView = m_impl->viewportDepth.view;
                wireDepthAtt.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
                wireDepthAtt.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
                wireDepthAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

                VkRenderingInfo wireRenderInfo{};
                wireRenderInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
                wireRenderInfo.renderArea = { {0, 0}, {vpW, vpH} };
                wireRenderInfo.layerCount = 1;
                wireRenderInfo.colorAttachmentCount = 1;
                wireRenderInfo.pColorAttachments = &wireColorAtt;
                wireRenderInfo.pDepthAttachment = &wireDepthAtt;

                vkCmdBeginRendering(vkCmd, &wireRenderInfo);
                vkCmdSetViewport(vkCmd, 0, 1, &viewport);
                vkCmdSetScissor(vkCmd, 0, 1, &scissor);
                vkCmdBindPipeline(vkCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_impl->bindlessWirePipeline.pipeline);
                m_impl->RefreshOwnedBindlessTextureSlotsForCurrentLayouts();
            m_impl->bindless.Bind(vkCmd, m_currentFrame);

                u32 currentWireMesh = kInvalidIndex;
                for (u32 drawIndex = 0; drawIndex < m_impl->sceneDrawCount; ++drawIndex)
                {
                    const auto& draw = m_impl->sceneDrawQueue[drawIndex];
                    if (draw.debugDrawMode == static_cast<u32>(BindlessMeshDrawDesc::DebugDrawMode::None))
                    {
                        continue;
                    }

                    const auto& mesh = m_impl->sceneMeshCache[draw.meshCacheIndex];
                    if (!mesh.valid)
                    {
                        continue;
                    }

                    BindlessPushConstants pc{ drawIndex, drawIndex };
                    vkCmdPushConstants(
                        vkCmd,
                        m_impl->bindless.PipelineLayout(),
                        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                        0,
                        sizeof(BindlessPushConstants),
                        &pc);

                    if (draw.meshCacheIndex != currentWireMesh)
                    {
                        VkBuffer vertBuffer = mesh.vertexBuffer.buffer;
                        VkDeviceSize vertOffset = 0;
                        vkCmdBindVertexBuffers(vkCmd, 0, 1, &vertBuffer, &vertOffset);
                        vkCmdBindIndexBuffer(vkCmd, mesh.indexBuffer.buffer, 0, VK_INDEX_TYPE_UINT32);
                        currentWireMesh = draw.meshCacheIndex;
                    }

                    if (draw.useTerrainPipeline)
                    {
                        GPU_SCOPED_TIMER(vkCmd, "Terrain debug overlay pass");
                        vkCmdDrawIndexed(vkCmd, draw.indexCount, 1, draw.indexOffset, 0, 0);
                    }
                    else
                    {
                        vkCmdDrawIndexed(vkCmd, draw.indexCount, 1, draw.indexOffset, 0, 0);
                    }
                }

                vkCmdEndRendering(vkCmd);
            }

            if (m_impl->editorBoundsDrawCount > 0
                && m_impl->editorBoundsPipeline.pipeline != VK_NULL_HANDLE)
            {
                VkRenderingAttachmentInfo overlayColorAtt{};
                overlayColorAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                overlayColorAtt.imageView = m_impl->viewportColor.view;
                overlayColorAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                overlayColorAtt.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
                overlayColorAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

                VkRenderingAttachmentInfo overlayDepthAtt{};
                overlayDepthAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                overlayDepthAtt.imageView = m_impl->viewportDepth.view;
                overlayDepthAtt.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
                overlayDepthAtt.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
                overlayDepthAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

                VkRenderingInfo overlayRenderInfo{};
                overlayRenderInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
                overlayRenderInfo.renderArea = { {0, 0}, {vpW, vpH} };
                overlayRenderInfo.layerCount = 1;
                overlayRenderInfo.colorAttachmentCount = 1;
                overlayRenderInfo.pColorAttachments = &overlayColorAtt;
                overlayRenderInfo.pDepthAttachment = &overlayDepthAtt;

                vkCmdBeginRendering(vkCmd, &overlayRenderInfo);
                vkCmdSetViewport(vkCmd, 0, 1, &viewport);
                vkCmdSetScissor(vkCmd, 0, 1, &scissor);
                vkCmdBindPipeline(vkCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_impl->editorBoundsPipeline.pipeline);

                u32 currentPrimitiveIndex = kEditorWirePrimitiveCount;

                for (u32 drawIndex = 0; drawIndex < m_impl->editorBoundsDrawCount; ++drawIndex)
                {
                    const Impl::EditorBoundsDrawItem& draw = m_impl->editorBoundsDrawQueue[drawIndex];
                    const u32 primitiveIndex = ToWirePrimitiveIndex(draw.primitive);
                    if (primitiveIndex >= kEditorWirePrimitiveCount
                        || !m_impl->editorWireReady[primitiveIndex]
                        || m_impl->editorWireIndexCount[primitiveIndex] == 0)
                    {
                        continue;
                    }

                    if (primitiveIndex != currentPrimitiveIndex)
                    {
                        VkBuffer boundsVertexBuffer = m_impl->editorWireVertexBuffers[primitiveIndex].buffer;
                        VkDeviceSize boundsVertexOffset = 0;
                        vkCmdBindVertexBuffers(vkCmd, 0, 1, &boundsVertexBuffer, &boundsVertexOffset);
                        vkCmdBindIndexBuffer(vkCmd, m_impl->editorWireIndexBuffers[primitiveIndex].buffer, 0, VK_INDEX_TYPE_UINT16);
                        currentPrimitiveIndex = primitiveIndex;
                    }

                    const Mat4x4 boundsMvp = Mat4x4(m_impl->viewProjection * draw.transform);

                    EditorBoundsPushConstants pc{};
                    std::memcpy(pc.mvp, boundsMvp.Data(), sizeof(pc.mvp));
                    pc.color[0] = draw.color.x;
                    pc.color[1] = draw.color.y;
                    pc.color[2] = draw.color.z;
                    pc.color[3] = draw.color.w;

                    vkCmdPushConstants(
                        vkCmd,
                        m_impl->editorBoundsPipeline.layout,
                        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                        0,
                        sizeof(EditorBoundsPushConstants),
                        &pc);
                    vkCmdDrawIndexed(vkCmd, m_impl->editorWireIndexCount[primitiveIndex], 1, 0, 0, 0);
                }

                vkCmdEndRendering(vkCmd);
            }

            const bool selectionEnabled = m_impl->editorSelectionConfig.enabled
                && m_impl->selectionMask.image != VK_NULL_HANDLE
                && m_impl->selectionEdge.image != VK_NULL_HANDLE;
            VkRect2D selectionWorkRect{ {0, 0}, {vpW, vpH} };
            if (selectionEnabled
                && m_impl->editorSelectionConfig.useSelectionRect
                && m_impl->editorSelectionConfig.debugView == EditorSelectionDebugView::None
                && vpW > 0
                && vpH > 0)
            {
                const u32 rectX = std::min(m_impl->editorSelectionConfig.selectionRectX, vpW - 1u);
                const u32 rectY = std::min(m_impl->editorSelectionConfig.selectionRectY, vpH - 1u);
                const u32 rectMaxX = static_cast<u32>(std::min<u64>(
                    static_cast<u64>(vpW),
                    static_cast<u64>(m_impl->editorSelectionConfig.selectionRectX)
                        + static_cast<u64>(m_impl->editorSelectionConfig.selectionRectWidth)));
                const u32 rectMaxY = static_cast<u32>(std::min<u64>(
                    static_cast<u64>(vpH),
                    static_cast<u64>(m_impl->editorSelectionConfig.selectionRectY)
                        + static_cast<u64>(m_impl->editorSelectionConfig.selectionRectHeight)));
                if (rectMaxX > rectX && rectMaxY > rectY)
                {
                    selectionWorkRect.offset.x = static_cast<i32>(rectX);
                    selectionWorkRect.offset.y = static_cast<i32>(rectY);
                    selectionWorkRect.extent.width = rectMaxX - rectX;
                    selectionWorkRect.extent.height = rectMaxY - rectY;
                }
            }
            const bool hasSelectedDraws = (m_impl->selectedSceneDrawCount > 0u);
            if (selectionEnabled)
            {
                VkImageMemoryBarrier2 maskBarrier{};
                maskBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
                maskBarrier.srcStageMask = (m_impl->selectionMaskLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
                    ? VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT
                    : VK_PIPELINE_STAGE_2_NONE;
                maskBarrier.srcAccessMask = (m_impl->selectionMaskLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
                    ? VK_ACCESS_2_SHADER_SAMPLED_READ_BIT
                    : VK_ACCESS_2_NONE;
                maskBarrier.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                maskBarrier.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
                maskBarrier.oldLayout = m_impl->selectionMaskLayout;
                maskBarrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                maskBarrier.image = m_impl->selectionMask.image;
                maskBarrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

                VkDependencyInfo maskDep{};
                maskDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
                maskDep.imageMemoryBarrierCount = 1;
                maskDep.pImageMemoryBarriers = &maskBarrier;
                vkCmdPipelineBarrier2(vkCmd, &maskDep);

                VkRenderingAttachmentInfo maskColorAtt{};
                maskColorAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                maskColorAtt.imageView = m_impl->selectionMask.view;
                maskColorAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                maskColorAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
                maskColorAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                maskColorAtt.clearValue.color = {{ 0.0f, 0.0f, 0.0f, 0.0f }};

                VkRenderingAttachmentInfo maskDepthAtt{};
                maskDepthAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                maskDepthAtt.imageView = m_impl->viewportDepth.view;
                maskDepthAtt.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
                maskDepthAtt.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
                maskDepthAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

                VkRenderingInfo maskRenderInfo{};
                maskRenderInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
                maskRenderInfo.renderArea = selectionWorkRect;
                maskRenderInfo.layerCount = 1;
                maskRenderInfo.colorAttachmentCount = 1;
                maskRenderInfo.pColorAttachments = &maskColorAtt;
                maskRenderInfo.pDepthAttachment = &maskDepthAtt;

                vkCmdBeginRendering(vkCmd, &maskRenderInfo);
                VkViewport maskViewport{ 0.0f, 0.0f, static_cast<f32>(vpW), static_cast<f32>(vpH), 0.0f, 1.0f };
                VkRect2D maskScissor = selectionWorkRect;
                vkCmdSetViewport(vkCmd, 0, 1, &maskViewport);
                vkCmdSetScissor(vkCmd, 0, 1, &maskScissor);
                m_impl->RefreshOwnedBindlessTextureSlotsForCurrentLayouts();
            m_impl->bindless.Bind(vkCmd, m_currentFrame);

                VkPipeline currentMaskPipeline = VK_NULL_HANDLE;
                u32 currentMaskMesh = kInvalidIndex;

                for (u32 selectedIndex = 0; selectedIndex < m_impl->selectedSceneDrawCount; ++selectedIndex)
                {
                    const u32 drawIndex = m_impl->selectedSceneDrawIndices[selectedIndex];
                    const auto& draw = m_impl->sceneDrawQueue[drawIndex];
                    const auto& mesh = m_impl->sceneMeshCache[draw.meshCacheIndex];
                    if (!mesh.valid)
                    {
                        continue;
                    }

                    const bool useSkinnedPipeline = draw.enableSkinning && mesh.vertexStride >= kSkinnedVertexStride;
                    const CachedPipeline* selectedPipeline = useSkinnedPipeline ? &m_impl->selectionMaskSkinnedPipeline : &m_impl->selectionMaskPipeline;
                    if (!useSkinnedPipeline && mesh.vertexStride != kBindlessVertexStride)
                    {
                        for (u32 i = 0; i < m_impl->selectionMaskStridePipelineCount; ++i)
                        {
                            const auto& variant = m_impl->selectionMaskStridePipelines[i];
                            if (variant.valid && variant.vertexStride == mesh.vertexStride)
                            {
                                selectedPipeline = &variant.pipeline;
                                break;
                            }
                        }
                    }

                    if (selectedPipeline->pipeline != currentMaskPipeline)
                    {
                        vkCmdBindPipeline(vkCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, selectedPipeline->pipeline);
                        currentMaskPipeline = selectedPipeline->pipeline;
                    }

                    BindlessPushConstants pc{ drawIndex, drawIndex };
                    vkCmdPushConstants(
                        vkCmd,
                        m_impl->bindless.PipelineLayout(),
                        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                        0,
                        sizeof(BindlessPushConstants),
                        &pc);

                    if (draw.meshCacheIndex != currentMaskMesh)
                    {
                        VkBuffer vertBuffer = mesh.vertexBuffer.buffer;
                        VkDeviceSize vertOffset = 0;
                        vkCmdBindVertexBuffers(vkCmd, 0, 1, &vertBuffer, &vertOffset);
                        vkCmdBindIndexBuffer(vkCmd, mesh.indexBuffer.buffer, 0, VK_INDEX_TYPE_UINT32);
                        currentMaskMesh = draw.meshCacheIndex;
                    }

                    vkCmdDrawIndexed(vkCmd, draw.indexCount, 1, draw.indexOffset, 0, 0);
                }

                vkCmdEndRendering(vkCmd);

                VkImageMemoryBarrier2 maskToRead{};
                maskToRead.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
                maskToRead.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                maskToRead.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
                maskToRead.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                maskToRead.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
                maskToRead.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                maskToRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                maskToRead.image = m_impl->selectionMask.image;
                maskToRead.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

                VkDependencyInfo maskToReadDep{};
                maskToReadDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
                maskToReadDep.imageMemoryBarrierCount = 1;
                maskToReadDep.pImageMemoryBarriers = &maskToRead;
                vkCmdPipelineBarrier2(vkCmd, &maskToReadDep);
                m_impl->selectionMaskLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

                if (hasSelectedDraws &&
                    m_impl->selectionMaskTexIndex != kInvalidIndex &&
                    m_impl->selectionEdgeTexIndex != kInvalidIndex)
                {
                    VkImageMemoryBarrier2 edgeBarrier{};
                    edgeBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
                    edgeBarrier.srcStageMask = (m_impl->selectionEdgeLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
                        ? VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT
                        : VK_PIPELINE_STAGE_2_NONE;
                    edgeBarrier.srcAccessMask = (m_impl->selectionEdgeLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
                        ? VK_ACCESS_2_SHADER_SAMPLED_READ_BIT
                        : VK_ACCESS_2_NONE;
                    edgeBarrier.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                    edgeBarrier.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
                    edgeBarrier.oldLayout = m_impl->selectionEdgeLayout;
                    edgeBarrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                    edgeBarrier.image = m_impl->selectionEdge.image;
                    edgeBarrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

                    VkDependencyInfo edgeDep{};
                    edgeDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
                    edgeDep.imageMemoryBarrierCount = 1;
                    edgeDep.pImageMemoryBarriers = &edgeBarrier;
                    vkCmdPipelineBarrier2(vkCmd, &edgeDep);

                    VkRenderingAttachmentInfo edgeColorAtt{};
                    edgeColorAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                    edgeColorAtt.imageView = m_impl->selectionEdge.view;
                    edgeColorAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                    edgeColorAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
                    edgeColorAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                    edgeColorAtt.clearValue.color = {{ 0.0f, 0.0f, 0.0f, 0.0f }};

                    VkRenderingInfo edgeRenderInfo{};
                    edgeRenderInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
                    edgeRenderInfo.renderArea = selectionWorkRect;
                    edgeRenderInfo.layerCount = 1;
                    edgeRenderInfo.colorAttachmentCount = 1;
                    edgeRenderInfo.pColorAttachments = &edgeColorAtt;

                    vkCmdBeginRendering(vkCmd, &edgeRenderInfo);
                    VkViewport fullscreenViewport{ 0.0f, 0.0f, static_cast<f32>(vpW), static_cast<f32>(vpH), 0.0f, 1.0f };
                    VkRect2D fullscreenScissor = selectionWorkRect;
                    vkCmdSetViewport(vkCmd, 0, 1, &fullscreenViewport);
                    vkCmdSetScissor(vkCmd, 0, 1, &fullscreenScissor);
                    vkCmdBindPipeline(vkCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_impl->selectionEdgePipeline.pipeline);
                    m_impl->RefreshOwnedBindlessTextureSlotsForCurrentLayouts();
            m_impl->bindless.Bind(vkCmd, m_currentFrame);
                    BindlessPushConstants edgePc{ m_impl->selectionMaskTexIndex, 0 };
                    vkCmdPushConstants(
                        vkCmd,
                        m_impl->bindless.PipelineLayout(),
                        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                        0,
                        sizeof(BindlessPushConstants),
                        &edgePc);
                    vkCmdDraw(vkCmd, 3, 1, 0, 0);
                    vkCmdEndRendering(vkCmd);

                    VkImageMemoryBarrier2 edgeToRead{};
                    edgeToRead.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
                    edgeToRead.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                    edgeToRead.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
                    edgeToRead.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                    edgeToRead.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
                    edgeToRead.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                    edgeToRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                    edgeToRead.image = m_impl->selectionEdge.image;
                    edgeToRead.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

                    VkDependencyInfo edgeToReadDep{};
                    edgeToReadDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
                    edgeToReadDep.imageMemoryBarrierCount = 1;
                    edgeToReadDep.pImageMemoryBarriers = &edgeToRead;
                    vkCmdPipelineBarrier2(vkCmd, &edgeToReadDep);
                    m_impl->selectionEdgeLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

                    VkRenderingAttachmentInfo compositeColorAtt{};
                    compositeColorAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                    compositeColorAtt.imageView = m_impl->viewportColor.view;
                    compositeColorAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                    compositeColorAtt.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
                    compositeColorAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

                    VkRenderingInfo compositeRenderInfo{};
                    compositeRenderInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
                    compositeRenderInfo.renderArea = selectionWorkRect;
                    compositeRenderInfo.layerCount = 1;
                    compositeRenderInfo.colorAttachmentCount = 1;
                    compositeRenderInfo.pColorAttachments = &compositeColorAtt;

                    vkCmdBeginRendering(vkCmd, &compositeRenderInfo);
                    vkCmdSetViewport(vkCmd, 0, 1, &fullscreenViewport);
                    vkCmdSetScissor(vkCmd, 0, 1, &fullscreenScissor);
                    vkCmdBindPipeline(vkCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_impl->selectionCompositePipeline.pipeline);
                    m_impl->RefreshOwnedBindlessTextureSlotsForCurrentLayouts();
            m_impl->bindless.Bind(vkCmd, m_currentFrame);
                    BindlessPushConstants compositePc{ m_impl->selectionEdgeTexIndex, 0 };
                    vkCmdPushConstants(
                        vkCmd,
                        m_impl->bindless.PipelineLayout(),
                        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                        0,
                        sizeof(BindlessPushConstants),
                        &compositePc);
                    vkCmdDraw(vkCmd, 3, 1, 0, 0);
                    vkCmdEndRendering(vkCmd);
                }
            }

        if ((m_impl->selectionPickRequestPending ||
             m_impl->editorSelectionConfig.debugView == EditorSelectionDebugView::IdBuffer)
            && m_impl->selectionPickColor.image != VK_NULL_HANDLE)
        {
            if (m_impl->selectionPickRequestPending)
            {
                VkImageMemoryBarrier2 toTransfer{};
                toTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
                toTransfer.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                toTransfer.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
                toTransfer.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
                toTransfer.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
                toTransfer.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                toTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                toTransfer.image = m_impl->selectionPickColor.image;
                toTransfer.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

                VkDependencyInfo toTransferDep{};
                toTransferDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
                toTransferDep.imageMemoryBarrierCount = 1;
                toTransferDep.pImageMemoryBarriers = &toTransfer;
                vkCmdPipelineBarrier2(vkCmd, &toTransferDep);

                const u32 copyX = std::min(
                    (m_impl->selectionPickWidth > 0) ? (m_impl->selectionPickWidth - 1) : 0,
                    (m_impl->selectionPickWidth * std::min(m_impl->selectionPickRequestX, vpW > 0 ? (vpW - 1) : 0)) / (vpW > 0 ? vpW : 1));
                const u32 copyY = std::min(
                    (m_impl->selectionPickHeight > 0) ? (m_impl->selectionPickHeight - 1) : 0,
                    (m_impl->selectionPickHeight * std::min(m_impl->selectionPickRequestY, vpH > 0 ? (vpH - 1) : 0)) / (vpH > 0 ? vpH : 1));

                VkBufferImageCopy copyRegion{};
                copyRegion.bufferOffset = 0;
                copyRegion.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                copyRegion.imageSubresource.mipLevel = 0;
                copyRegion.imageSubresource.baseArrayLayer = 0;
                copyRegion.imageSubresource.layerCount = 1;
                copyRegion.imageOffset = { static_cast<i32>(copyX), static_cast<i32>(copyY), 0 };
                copyRegion.imageExtent = { 1, 1, 1 };
                vkCmdCopyImageToBuffer(
                    vkCmd,
                    m_impl->selectionPickColor.image,
                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    m_impl->selectionPickReadback[m_currentFrame].buffer.buffer,
                    1,
                    &copyRegion);

                m_impl->selectionPickReadback[m_currentFrame].pending = true;
                m_impl->selectionPickRequestPending = false;

                VkImageMemoryBarrier2 toShaderRead{};
                toShaderRead.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
                toShaderRead.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
                toShaderRead.srcAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
                toShaderRead.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                toShaderRead.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
                toShaderRead.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                toShaderRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                toShaderRead.image = m_impl->selectionPickColor.image;
                toShaderRead.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

                VkDependencyInfo toShaderReadDep{};
                toShaderReadDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
                toShaderReadDep.imageMemoryBarrierCount = 1;
                toShaderReadDep.pImageMemoryBarriers = &toShaderRead;
                vkCmdPipelineBarrier2(vkCmd, &toShaderReadDep);
            }
            else
            {
                VkImageMemoryBarrier2 pickToShaderRead{};
                pickToShaderRead.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
                pickToShaderRead.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                pickToShaderRead.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
                pickToShaderRead.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                pickToShaderRead.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
                pickToShaderRead.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                pickToShaderRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                pickToShaderRead.image = m_impl->selectionPickColor.image;
                pickToShaderRead.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

                VkDependencyInfo pickToShaderReadDep{};
                pickToShaderReadDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
                pickToShaderReadDep.imageMemoryBarrierCount = 1;
                pickToShaderReadDep.pImageMemoryBarriers = &pickToShaderRead;
                vkCmdPipelineBarrier2(vkCmd, &pickToShaderReadDep);
            }

            m_impl->selectionPickColorLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }

        TracyVkZoneTransient(m_impl->tracyVkCtx, tracyPostZone, vkCmd, "Post processing", true);

        const bool canRunSsao =
            m_impl->ssaoEnabled &&
            m_impl->viewportDepthTexIndex != kInvalidIndex &&
            m_impl->ssaoRawTexIndex != kInvalidIndex &&
            m_impl->ssaoBlurTexIndex != kInvalidIndex &&
            m_impl->ssaoWidth > 0 &&
            m_impl->ssaoHeight > 0 &&
            m_impl->ssaoPipeline.pipeline != VK_NULL_HANDLE &&
            m_impl->ssaoBlurPipeline.pipeline != VK_NULL_HANDLE &&
            m_impl->ssaoCompositePipeline.pipeline != VK_NULL_HANDLE;

        const bool canRunDepthDebug =
            m_impl->depthDebugTexIndex != kInvalidIndex &&
            m_impl->depthDebugPipeline.pipeline != VK_NULL_HANDLE;

        const bool canRunBloom =
            m_impl->postProcessSettings.enableBloom &&
            m_impl->viewportColorTexIndex != kInvalidIndex &&
            m_impl->bloomDebugTexIndex != kInvalidIndex &&
            m_impl->bloomColorTexIndex != kInvalidIndex &&
            m_impl->bloomExtractPipeline.pipeline != VK_NULL_HANDLE &&
            m_impl->bloomCompositePipeline.pipeline != VK_NULL_HANDLE;

        const bool canRunTonemap =
            m_impl->tonemapDisplayPipeline.pipeline != VK_NULL_HANDLE &&
            m_impl->tonemapColor.image != VK_NULL_HANDLE;

        const bool canRunFxaa =
            m_impl->postProcessSettings.antiAliasingMode == AntiAliasingMode::FXAA &&
            m_impl->fxaaPipeline.pipeline != VK_NULL_HANDLE;

        const bool canRunTaa =
            IsTaaMode(m_impl->postProcessSettings.antiAliasingMode) &&
            m_impl->viewportDepthTexIndex != kInvalidIndex &&
            m_impl->taaHistoryColorTexIndex != kInvalidIndex &&
            m_impl->taaHistoryDepthTexIndex != kInvalidIndex &&
            m_impl->taaPipeline.pipeline != VK_NULL_HANDLE;

        const bool canRunSmaa =
            IsSmaaMode(m_impl->postProcessSettings.antiAliasingMode) &&
            m_impl->viewportDepthTexIndex != kInvalidIndex &&
            m_impl->smaaEdgesTexIndex != kInvalidIndex &&
            m_impl->smaaBlendTexIndex != kInvalidIndex &&
            m_impl->smaaEdgePipeline.pipeline != VK_NULL_HANDLE &&
            m_impl->smaaBlendPipeline.pipeline != VK_NULL_HANDLE &&
            m_impl->smaaNeighborhoodPipeline.pipeline != VK_NULL_HANDLE;

        if (canRunSsao || canRunDepthDebug || canRunTaa || canRunSmaa)
        {
            if (m_impl->viewportDepthLayout == VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL)
            {
                VkImageMemoryBarrier2 depthToRead{};
                depthToRead.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
                depthToRead.srcStageMask = VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
                depthToRead.srcAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
                depthToRead.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                depthToRead.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
                depthToRead.oldLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
                depthToRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                depthToRead.image = m_impl->viewportDepth.image;
                depthToRead.subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 };

                VkDependencyInfo depthToReadDep{};
                depthToReadDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
                depthToReadDep.imageMemoryBarrierCount = 1;
                depthToReadDep.pImageMemoryBarriers = &depthToRead;
                vkCmdPipelineBarrier2(vkCmd, &depthToReadDep);
                m_impl->viewportDepthLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            }
        }

        if (canRunSsao)
        {
            VkImageMemoryBarrier2 ssaoRawToColor{};
            ssaoRawToColor.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            ssaoRawToColor.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            ssaoRawToColor.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            ssaoRawToColor.oldLayout = m_impl->ssaoRawLayout;
            ssaoRawToColor.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            ssaoRawToColor.image = m_impl->ssaoRaw.image;
            ssaoRawToColor.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            if (m_impl->ssaoRawLayout == VK_IMAGE_LAYOUT_UNDEFINED)
            {
                ssaoRawToColor.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
                ssaoRawToColor.srcAccessMask = VK_ACCESS_2_NONE;
            }
            else
            {
                ssaoRawToColor.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                ssaoRawToColor.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            }

            VkDependencyInfo ssaoRawDep{};
            ssaoRawDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            ssaoRawDep.imageMemoryBarrierCount = 1;
            ssaoRawDep.pImageMemoryBarriers = &ssaoRawToColor;
            vkCmdPipelineBarrier2(vkCmd, &ssaoRawDep);

            VkRenderingAttachmentInfo ssaoRawAtt{};
            ssaoRawAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            ssaoRawAtt.imageView = m_impl->ssaoRaw.view;
            ssaoRawAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            ssaoRawAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            ssaoRawAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            ssaoRawAtt.clearValue.color = {{ 1.0f, 1.0f, 1.0f, 1.0f }};

            VkRenderingInfo ssaoRawInfo{};
            ssaoRawInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
            ssaoRawInfo.renderArea = { {0, 0}, {m_impl->ssaoWidth, m_impl->ssaoHeight} };
            ssaoRawInfo.layerCount = 1;
            ssaoRawInfo.colorAttachmentCount = 1;
            ssaoRawInfo.pColorAttachments = &ssaoRawAtt;

            vkCmdBeginRendering(vkCmd, &ssaoRawInfo);
            VkViewport ssaoViewport{ 0.0f, 0.0f, static_cast<f32>(m_impl->ssaoWidth), static_cast<f32>(m_impl->ssaoHeight), 0.0f, 1.0f };
            VkRect2D ssaoScissor{ {0, 0}, {m_impl->ssaoWidth, m_impl->ssaoHeight} };
            vkCmdSetViewport(vkCmd, 0, 1, &ssaoViewport);
            vkCmdSetScissor(vkCmd, 0, 1, &ssaoScissor);
            vkCmdBindPipeline(vkCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_impl->ssaoPipeline.pipeline);
            m_impl->RefreshOwnedBindlessTextureSlotsForCurrentLayouts();
            m_impl->bindless.Bind(vkCmd, m_currentFrame);
            const BindlessPushConstants ssaoPc{ m_impl->viewportDepthTexIndex, 0u };
            vkCmdPushConstants(
                vkCmd,
                m_impl->bindless.PipelineLayout(),
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                0,
                sizeof(BindlessPushConstants),
                &ssaoPc);
            vkCmdDraw(vkCmd, 3, 1, 0, 0);
            vkCmdEndRendering(vkCmd);
            m_impl->ssaoRawLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

            VkImageMemoryBarrier2 ssaoRawToRead{};
            ssaoRawToRead.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            ssaoRawToRead.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            ssaoRawToRead.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            ssaoRawToRead.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            ssaoRawToRead.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            ssaoRawToRead.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            ssaoRawToRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            ssaoRawToRead.image = m_impl->ssaoRaw.image;
            ssaoRawToRead.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

            VkDependencyInfo ssaoRawToReadDep{};
            ssaoRawToReadDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            ssaoRawToReadDep.imageMemoryBarrierCount = 1;
            ssaoRawToReadDep.pImageMemoryBarriers = &ssaoRawToRead;
            vkCmdPipelineBarrier2(vkCmd, &ssaoRawToReadDep);
            m_impl->ssaoRawLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

            VkImageMemoryBarrier2 ssaoBlurToColor{};
            ssaoBlurToColor.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            ssaoBlurToColor.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            ssaoBlurToColor.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            ssaoBlurToColor.oldLayout = m_impl->ssaoBlurLayout;
            ssaoBlurToColor.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            ssaoBlurToColor.image = m_impl->ssaoBlur.image;
            ssaoBlurToColor.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            if (m_impl->ssaoBlurLayout == VK_IMAGE_LAYOUT_UNDEFINED)
            {
                ssaoBlurToColor.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
                ssaoBlurToColor.srcAccessMask = VK_ACCESS_2_NONE;
            }
            else
            {
                ssaoBlurToColor.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                ssaoBlurToColor.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            }

            VkDependencyInfo ssaoBlurDep{};
            ssaoBlurDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            ssaoBlurDep.imageMemoryBarrierCount = 1;
            ssaoBlurDep.pImageMemoryBarriers = &ssaoBlurToColor;
            vkCmdPipelineBarrier2(vkCmd, &ssaoBlurDep);

            VkRenderingAttachmentInfo ssaoBlurAtt{};
            ssaoBlurAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            ssaoBlurAtt.imageView = m_impl->ssaoBlur.view;
            ssaoBlurAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            ssaoBlurAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            ssaoBlurAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            ssaoBlurAtt.clearValue.color = {{ 1.0f, 1.0f, 1.0f, 1.0f }};

            VkRenderingInfo ssaoBlurInfo{};
            ssaoBlurInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
            ssaoBlurInfo.renderArea = { {0, 0}, {m_impl->ssaoWidth, m_impl->ssaoHeight} };
            ssaoBlurInfo.layerCount = 1;
            ssaoBlurInfo.colorAttachmentCount = 1;
            ssaoBlurInfo.pColorAttachments = &ssaoBlurAtt;

            vkCmdBeginRendering(vkCmd, &ssaoBlurInfo);
            vkCmdSetViewport(vkCmd, 0, 1, &ssaoViewport);
            vkCmdSetScissor(vkCmd, 0, 1, &ssaoScissor);
            vkCmdBindPipeline(vkCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_impl->ssaoBlurPipeline.pipeline);
            m_impl->RefreshOwnedBindlessTextureSlotsForCurrentLayouts();
            m_impl->bindless.Bind(vkCmd, m_currentFrame);
            const BindlessPushConstants ssaoBlurPc{ m_impl->ssaoRawTexIndex, m_impl->viewportDepthTexIndex };
            vkCmdPushConstants(
                vkCmd,
                m_impl->bindless.PipelineLayout(),
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                0,
                sizeof(BindlessPushConstants),
                &ssaoBlurPc);
            vkCmdDraw(vkCmd, 3, 1, 0, 0);
            vkCmdEndRendering(vkCmd);
            m_impl->ssaoBlurLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

            VkImageMemoryBarrier2 ssaoBlurToRead{};
            ssaoBlurToRead.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            ssaoBlurToRead.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            ssaoBlurToRead.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            ssaoBlurToRead.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            ssaoBlurToRead.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            ssaoBlurToRead.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            ssaoBlurToRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            ssaoBlurToRead.image = m_impl->ssaoBlur.image;
            ssaoBlurToRead.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

            VkDependencyInfo ssaoBlurToReadDep{};
            ssaoBlurToReadDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            ssaoBlurToReadDep.imageMemoryBarrierCount = 1;
            ssaoBlurToReadDep.pImageMemoryBarriers = &ssaoBlurToRead;
            vkCmdPipelineBarrier2(vkCmd, &ssaoBlurToReadDep);
            m_impl->ssaoBlurLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

            VkRenderingAttachmentInfo ssaoCompositeAtt{};
            ssaoCompositeAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            ssaoCompositeAtt.imageView = m_impl->viewportColor.view;
            ssaoCompositeAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            ssaoCompositeAtt.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            ssaoCompositeAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

            VkRenderingInfo ssaoCompositeInfo{};
            ssaoCompositeInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
            ssaoCompositeInfo.renderArea = { {0, 0}, {vpW, vpH} };
            ssaoCompositeInfo.layerCount = 1;
            ssaoCompositeInfo.colorAttachmentCount = 1;
            ssaoCompositeInfo.pColorAttachments = &ssaoCompositeAtt;

            vkCmdBeginRendering(vkCmd, &ssaoCompositeInfo);
            VkViewport compositeViewport{ 0.0f, 0.0f, static_cast<f32>(vpW), static_cast<f32>(vpH), 0.0f, 1.0f };
            VkRect2D compositeScissor{ {0, 0}, {vpW, vpH} };
            vkCmdSetViewport(vkCmd, 0, 1, &compositeViewport);
            vkCmdSetScissor(vkCmd, 0, 1, &compositeScissor);
            vkCmdBindPipeline(vkCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_impl->ssaoCompositePipeline.pipeline);
            m_impl->RefreshOwnedBindlessTextureSlotsForCurrentLayouts();
            m_impl->bindless.Bind(vkCmd, m_currentFrame);
            const BindlessPushConstants ssaoCompositePc{ m_impl->ssaoBlurTexIndex, m_impl->viewportDepthTexIndex };
            vkCmdPushConstants(
                vkCmd,
                m_impl->bindless.PipelineLayout(),
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                0,
                sizeof(BindlessPushConstants),
                &ssaoCompositePc);
            vkCmdDraw(vkCmd, 3, 1, 0, 0);
            vkCmdEndRendering(vkCmd);
        }

        if (canRunDepthDebug)
        {
            VkImageMemoryBarrier2 depthDebugToColor{};
            depthDebugToColor.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            depthDebugToColor.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            depthDebugToColor.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            depthDebugToColor.oldLayout = m_impl->depthDebugLayout;
            depthDebugToColor.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            depthDebugToColor.image = m_impl->depthDebug.image;
            depthDebugToColor.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            if (m_impl->depthDebugLayout == VK_IMAGE_LAYOUT_UNDEFINED)
            {
                depthDebugToColor.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
                depthDebugToColor.srcAccessMask = VK_ACCESS_2_NONE;
            }
            else
            {
                depthDebugToColor.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                depthDebugToColor.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            }

            VkDependencyInfo depthDebugDep{};
            depthDebugDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            depthDebugDep.imageMemoryBarrierCount = 1;
            depthDebugDep.pImageMemoryBarriers = &depthDebugToColor;
            vkCmdPipelineBarrier2(vkCmd, &depthDebugDep);

            VkRenderingAttachmentInfo depthDebugAtt{};
            depthDebugAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            depthDebugAtt.imageView = m_impl->depthDebug.view;
            depthDebugAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            depthDebugAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            depthDebugAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            depthDebugAtt.clearValue.color = {{ 1.0f, 1.0f, 1.0f, 1.0f }};

            VkRenderingInfo depthDebugInfo{};
            depthDebugInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
            depthDebugInfo.renderArea = { {0, 0}, {vpW, vpH} };
            depthDebugInfo.layerCount = 1;
            depthDebugInfo.colorAttachmentCount = 1;
            depthDebugInfo.pColorAttachments = &depthDebugAtt;

            vkCmdBeginRendering(vkCmd, &depthDebugInfo);
            VkViewport depthDebugViewport{ 0.0f, 0.0f, static_cast<f32>(vpW), static_cast<f32>(vpH), 0.0f, 1.0f };
            VkRect2D depthDebugScissor{ {0, 0}, {vpW, vpH} };
            vkCmdSetViewport(vkCmd, 0, 1, &depthDebugViewport);
            vkCmdSetScissor(vkCmd, 0, 1, &depthDebugScissor);
            vkCmdBindPipeline(vkCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_impl->depthDebugPipeline.pipeline);
            m_impl->RefreshOwnedBindlessTextureSlotsForCurrentLayouts();
            m_impl->bindless.Bind(vkCmd, m_currentFrame);
            const BindlessPushConstants depthDebugPc{ m_impl->viewportDepthTexIndex, 0u };
            vkCmdPushConstants(
                vkCmd,
                m_impl->bindless.PipelineLayout(),
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                0,
                sizeof(BindlessPushConstants),
                &depthDebugPc);
            vkCmdDraw(vkCmd, 3, 1, 0, 0);
            vkCmdEndRendering(vkCmd);
            m_impl->depthDebugLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

            VkImageMemoryBarrier2 depthDebugToRead{};
            depthDebugToRead.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            depthDebugToRead.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            depthDebugToRead.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            depthDebugToRead.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            depthDebugToRead.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            depthDebugToRead.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            depthDebugToRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            depthDebugToRead.image = m_impl->depthDebug.image;
            depthDebugToRead.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

            VkDependencyInfo depthDebugToReadDep{};
            depthDebugToReadDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            depthDebugToReadDep.imageMemoryBarrierCount = 1;
            depthDebugToReadDep.pImageMemoryBarriers = &depthDebugToRead;
            vkCmdPipelineBarrier2(vkCmd, &depthDebugToReadDep);
            m_impl->depthDebugLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }

        bool bloomApplied = false;
        if (canRunBloom)
        {
            CPU_SCOPED_TIMER("Bloom");
            GPU_SCOPED_TIMER(vkCmd, "Bloom");

            VkImageMemoryBarrier2 sceneToRead{};
            sceneToRead.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            sceneToRead.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            sceneToRead.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            sceneToRead.oldLayout = m_impl->viewportColorLayout;
            sceneToRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            sceneToRead.image = m_impl->viewportColor.image;
            sceneToRead.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            if (m_impl->viewportColorLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
            {
                sceneToRead.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                sceneToRead.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            }
            else if (m_impl->viewportColorLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            {
                sceneToRead.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                sceneToRead.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            }
            else
            {
                sceneToRead.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
                sceneToRead.srcAccessMask = VK_ACCESS_2_NONE;
            }

            VkDependencyInfo sceneToReadDep{};
            sceneToReadDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            sceneToReadDep.imageMemoryBarrierCount = 1;
            sceneToReadDep.pImageMemoryBarriers = &sceneToRead;
            vkCmdPipelineBarrier2(vkCmd, &sceneToReadDep);
            m_impl->viewportColorLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

            VkImageMemoryBarrier2 bloomDebugToColor{};
            bloomDebugToColor.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            bloomDebugToColor.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            bloomDebugToColor.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            bloomDebugToColor.oldLayout = m_impl->bloomDebugLayout;
            bloomDebugToColor.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            bloomDebugToColor.image = m_impl->bloomDebug.image;
            bloomDebugToColor.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            if (m_impl->bloomDebugLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            {
                bloomDebugToColor.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                bloomDebugToColor.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            }
            else
            {
                bloomDebugToColor.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
                bloomDebugToColor.srcAccessMask = VK_ACCESS_2_NONE;
            }

            VkDependencyInfo bloomDebugToColorDep{};
            bloomDebugToColorDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            bloomDebugToColorDep.imageMemoryBarrierCount = 1;
            bloomDebugToColorDep.pImageMemoryBarriers = &bloomDebugToColor;
            vkCmdPipelineBarrier2(vkCmd, &bloomDebugToColorDep);

            VkRenderingAttachmentInfo bloomDebugAtt{};
            bloomDebugAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            bloomDebugAtt.imageView = m_impl->bloomDebug.view;
            bloomDebugAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            bloomDebugAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            bloomDebugAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            bloomDebugAtt.clearValue.color = {{ 0.0f, 0.0f, 0.0f, 1.0f }};

            VkRenderingInfo bloomDebugInfo{};
            bloomDebugInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
            bloomDebugInfo.renderArea = { {0, 0}, {vpW, vpH} };
            bloomDebugInfo.layerCount = 1;
            bloomDebugInfo.colorAttachmentCount = 1;
            bloomDebugInfo.pColorAttachments = &bloomDebugAtt;

            vkCmdBeginRendering(vkCmd, &bloomDebugInfo);
            VkViewport bloomViewport{ 0.0f, 0.0f, static_cast<f32>(vpW), static_cast<f32>(vpH), 0.0f, 1.0f };
            VkRect2D bloomScissor{ {0, 0}, {vpW, vpH} };
            vkCmdSetViewport(vkCmd, 0, 1, &bloomViewport);
            vkCmdSetScissor(vkCmd, 0, 1, &bloomScissor);
            vkCmdBindPipeline(vkCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_impl->bloomExtractPipeline.pipeline);
            m_impl->RefreshOwnedBindlessTextureSlotsForCurrentLayouts();
            m_impl->bindless.Bind(vkCmd, m_currentFrame);
            const BindlessPushConstants bloomExtractPc{
                m_impl->viewportColorTexIndex,
                PackFloatBits(m_impl->postProcessSettings.bloomThreshold),
                PackFloatBits(m_impl->postProcessSettings.bloomIntensity),
                m_impl->gbufferEmissiveTexIndex
            };
            vkCmdPushConstants(
                vkCmd,
                m_impl->bindless.PipelineLayout(),
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                0,
                sizeof(BindlessPushConstants),
                &bloomExtractPc);
            vkCmdDraw(vkCmd, 3, 1, 0, 0);
            vkCmdEndRendering(vkCmd);
            m_impl->bloomDebugLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

            VkImageMemoryBarrier2 bloomDebugToRead{};
            bloomDebugToRead.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            bloomDebugToRead.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            bloomDebugToRead.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            bloomDebugToRead.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            bloomDebugToRead.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            bloomDebugToRead.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            bloomDebugToRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            bloomDebugToRead.image = m_impl->bloomDebug.image;
            bloomDebugToRead.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

            VkDependencyInfo bloomDebugToReadDep{};
            bloomDebugToReadDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            bloomDebugToReadDep.imageMemoryBarrierCount = 1;
            bloomDebugToReadDep.pImageMemoryBarriers = &bloomDebugToRead;
            vkCmdPipelineBarrier2(vkCmd, &bloomDebugToReadDep);
            m_impl->bloomDebugLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

            VkImageMemoryBarrier2 bloomColorToColor{};
            bloomColorToColor.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            bloomColorToColor.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            bloomColorToColor.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            bloomColorToColor.oldLayout = m_impl->bloomColorLayout;
            bloomColorToColor.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            bloomColorToColor.image = m_impl->bloomColor.image;
            bloomColorToColor.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            if (m_impl->bloomColorLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            {
                bloomColorToColor.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                bloomColorToColor.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            }
            else
            {
                bloomColorToColor.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
                bloomColorToColor.srcAccessMask = VK_ACCESS_2_NONE;
            }

            VkDependencyInfo bloomColorToColorDep{};
            bloomColorToColorDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            bloomColorToColorDep.imageMemoryBarrierCount = 1;
            bloomColorToColorDep.pImageMemoryBarriers = &bloomColorToColor;
            vkCmdPipelineBarrier2(vkCmd, &bloomColorToColorDep);

            VkRenderingAttachmentInfo bloomColorAtt{};
            bloomColorAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            bloomColorAtt.imageView = m_impl->bloomColor.view;
            bloomColorAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            bloomColorAtt.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            bloomColorAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

            VkRenderingInfo bloomColorInfo{};
            bloomColorInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
            bloomColorInfo.renderArea = { {0, 0}, {vpW, vpH} };
            bloomColorInfo.layerCount = 1;
            bloomColorInfo.colorAttachmentCount = 1;
            bloomColorInfo.pColorAttachments = &bloomColorAtt;

            vkCmdBeginRendering(vkCmd, &bloomColorInfo);
            vkCmdSetViewport(vkCmd, 0, 1, &bloomViewport);
            vkCmdSetScissor(vkCmd, 0, 1, &bloomScissor);
            vkCmdBindPipeline(vkCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_impl->bloomCompositePipeline.pipeline);
            m_impl->RefreshOwnedBindlessTextureSlotsForCurrentLayouts();
            m_impl->bindless.Bind(vkCmd, m_currentFrame);
            const BindlessPushConstants bloomCompositePc{
                m_impl->bloomDebugTexIndex,
                0u
            };
            vkCmdPushConstants(
                vkCmd,
                m_impl->bindless.PipelineLayout(),
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                0,
                sizeof(BindlessPushConstants),
                &bloomCompositePc);
            vkCmdDraw(vkCmd, 3, 1, 0, 0);
            vkCmdEndRendering(vkCmd);
            m_impl->bloomColorLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            bloomApplied = true;
        }

        const u32 aaSourceTexIndex = m_impl->viewportColorTexIndex;
        VkImage aaSourceImage = m_impl->viewportColor.image;
        VkImageLayout* aaSourceLayout = &m_impl->viewportColorLayout;
        const bool runFxaa = canRunFxaa && aaSourceTexIndex != kInvalidIndex;
        const bool runTaa = canRunTaa && aaSourceTexIndex != kInvalidIndex;
        const bool runSmaa = canRunSmaa && aaSourceTexIndex != kInvalidIndex;

        if (runFxaa)
        {
            CPU_SCOPED_TIMER("FXAA");
            GPU_SCOPED_TIMER(vkCmd, "FXAA");

            VkImageMemoryBarrier2 colorToRead{};
            colorToRead.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            colorToRead.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            colorToRead.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            colorToRead.oldLayout = *aaSourceLayout;
            colorToRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            colorToRead.image = aaSourceImage;
            colorToRead.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            if (*aaSourceLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
            {
                colorToRead.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                colorToRead.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            }
            else if (*aaSourceLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            {
                colorToRead.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                colorToRead.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            }
            else
            {
                colorToRead.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
                colorToRead.srcAccessMask = VK_ACCESS_2_NONE;
            }

            VkDependencyInfo colorToReadDep{};
            colorToReadDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            colorToReadDep.imageMemoryBarrierCount = 1;
            colorToReadDep.pImageMemoryBarriers = &colorToRead;
            vkCmdPipelineBarrier2(vkCmd, &colorToReadDep);
            *aaSourceLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

            VkImageMemoryBarrier2 fxaaToColor{};
            fxaaToColor.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            fxaaToColor.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            fxaaToColor.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            fxaaToColor.oldLayout = m_impl->fxaaColorLayout;
            fxaaToColor.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            fxaaToColor.image = m_impl->fxaaColor.image;
            fxaaToColor.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            if (m_impl->fxaaColorLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            {
                fxaaToColor.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                fxaaToColor.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            }
            else
            {
                fxaaToColor.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
                fxaaToColor.srcAccessMask = VK_ACCESS_2_NONE;
            }

            VkDependencyInfo fxaaToColorDep{};
            fxaaToColorDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            fxaaToColorDep.imageMemoryBarrierCount = 1;
            fxaaToColorDep.pImageMemoryBarriers = &fxaaToColor;
            vkCmdPipelineBarrier2(vkCmd, &fxaaToColorDep);

            VkRenderingAttachmentInfo fxaaAtt{};
            fxaaAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            fxaaAtt.imageView = m_impl->fxaaColor.view;
            fxaaAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            fxaaAtt.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            fxaaAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

            VkRenderingInfo fxaaInfo{};
            fxaaInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
            fxaaInfo.renderArea = { {0, 0}, {vpW, vpH} };
            fxaaInfo.layerCount = 1;
            fxaaInfo.colorAttachmentCount = 1;
            fxaaInfo.pColorAttachments = &fxaaAtt;

            vkCmdBeginRendering(vkCmd, &fxaaInfo);
            VkViewport fxaaViewport{ 0.0f, 0.0f, static_cast<f32>(vpW), static_cast<f32>(vpH), 0.0f, 1.0f };
            VkRect2D fxaaScissor{ {0, 0}, {vpW, vpH} };
            vkCmdSetViewport(vkCmd, 0, 1, &fxaaViewport);
            vkCmdSetScissor(vkCmd, 0, 1, &fxaaScissor);
            vkCmdBindPipeline(vkCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_impl->fxaaPipeline.pipeline);
            m_impl->RefreshOwnedBindlessTextureSlotsForCurrentLayouts();
            m_impl->bindless.Bind(vkCmd, m_currentFrame);
            const BindlessPushConstants fxaaPc{
                aaSourceTexIndex,
                PackFxaaParams(
                    m_impl->postProcessSettings.fxaaEdgeThreshold,
                    m_impl->postProcessSettings.fxaaSubpixelBlend)
            };
            vkCmdPushConstants(
                vkCmd,
                m_impl->bindless.PipelineLayout(),
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                0,
                sizeof(BindlessPushConstants),
                &fxaaPc);
            vkCmdDraw(vkCmd, 3, 1, 0, 0);
            vkCmdEndRendering(vkCmd);
            m_impl->fxaaColorLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        }

        if (runTaa)
        {
            CPU_SCOPED_TIMER("TAA");
            GPU_SCOPED_TIMER(vkCmd, "TAA");

            VkImageMemoryBarrier2 colorToRead{};
            colorToRead.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            colorToRead.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            colorToRead.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            colorToRead.oldLayout = *aaSourceLayout;
            colorToRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            colorToRead.image = aaSourceImage;
            colorToRead.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            if (*aaSourceLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
            {
                colorToRead.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                colorToRead.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            }
            else if (*aaSourceLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            {
                colorToRead.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                colorToRead.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            }
            else
            {
                colorToRead.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
                colorToRead.srcAccessMask = VK_ACCESS_2_NONE;
            }

            VkDependencyInfo colorToReadDep{};
            colorToReadDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            colorToReadDep.imageMemoryBarrierCount = 1;
            colorToReadDep.pImageMemoryBarriers = &colorToRead;
            vkCmdPipelineBarrier2(vkCmd, &colorToReadDep);
            *aaSourceLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

            VkImageMemoryBarrier2 taaHistColorToRead{};
            taaHistColorToRead.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            taaHistColorToRead.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            taaHistColorToRead.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            taaHistColorToRead.oldLayout = m_impl->taaHistoryColorLayout;
            taaHistColorToRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            taaHistColorToRead.image = m_impl->taaHistoryColor.image;
            taaHistColorToRead.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            if (m_impl->taaHistoryColorLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)
            {
                taaHistColorToRead.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
                taaHistColorToRead.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
            }
            else if (m_impl->taaHistoryColorLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            {
                taaHistColorToRead.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                taaHistColorToRead.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            }
            else
            {
                taaHistColorToRead.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
                taaHistColorToRead.srcAccessMask = VK_ACCESS_2_NONE;
            }

            VkImageMemoryBarrier2 taaHistDepthToReadPre{};
            taaHistDepthToReadPre.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            taaHistDepthToReadPre.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            taaHistDepthToReadPre.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            taaHistDepthToReadPre.oldLayout = m_impl->taaHistoryDepthLayout;
            taaHistDepthToReadPre.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            taaHistDepthToReadPre.image = m_impl->taaHistoryDepth.image;
            taaHistDepthToReadPre.subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 };
            if (m_impl->taaHistoryDepthLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)
            {
                taaHistDepthToReadPre.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
                taaHistDepthToReadPre.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
            }
            else if (m_impl->taaHistoryDepthLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            {
                taaHistDepthToReadPre.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                taaHistDepthToReadPre.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            }
            else
            {
                taaHistDepthToReadPre.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
                taaHistDepthToReadPre.srcAccessMask = VK_ACCESS_2_NONE;
            }

            VkImageMemoryBarrier2 taaHistPreBarriers[] =
            {
                taaHistColorToRead,
                taaHistDepthToReadPre
            };

            VkDependencyInfo taaHistPreDep{};
            taaHistPreDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            taaHistPreDep.imageMemoryBarrierCount = 2;
            taaHistPreDep.pImageMemoryBarriers = taaHistPreBarriers;
            vkCmdPipelineBarrier2(vkCmd, &taaHistPreDep);
            m_impl->taaHistoryColorLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            m_impl->taaHistoryDepthLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

            VkImageMemoryBarrier2 taaToColor{};
            taaToColor.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            taaToColor.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            taaToColor.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            taaToColor.oldLayout = m_impl->taaColorLayout;
            taaToColor.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            taaToColor.image = m_impl->taaColor.image;
            taaToColor.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            if (m_impl->taaColorLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            {
                taaToColor.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                taaToColor.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            }
            else if (m_impl->taaColorLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
            {
                taaToColor.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
                taaToColor.srcAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
            }
            else
            {
                taaToColor.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
                taaToColor.srcAccessMask = VK_ACCESS_2_NONE;
            }

            VkDependencyInfo taaToColorDep{};
            taaToColorDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            taaToColorDep.imageMemoryBarrierCount = 1;
            taaToColorDep.pImageMemoryBarriers = &taaToColor;
            vkCmdPipelineBarrier2(vkCmd, &taaToColorDep);

            VkRenderingAttachmentInfo taaAtt{};
            taaAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            taaAtt.imageView = m_impl->taaColor.view;
            taaAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            taaAtt.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            taaAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

            VkRenderingInfo taaInfo{};
            taaInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
            taaInfo.renderArea = { {0, 0}, {vpW, vpH} };
            taaInfo.layerCount = 1;
            taaInfo.colorAttachmentCount = 1;
            taaInfo.pColorAttachments = &taaAtt;

            vkCmdBeginRendering(vkCmd, &taaInfo);
            VkViewport taaViewport{ 0.0f, 0.0f, static_cast<f32>(vpW), static_cast<f32>(vpH), 0.0f, 1.0f };
            VkRect2D taaScissor{ {0, 0}, {vpW, vpH} };
            vkCmdSetViewport(vkCmd, 0, 1, &taaViewport);
            vkCmdSetScissor(vkCmd, 0, 1, &taaScissor);
            vkCmdBindPipeline(vkCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_impl->taaPipeline.pipeline);
            m_impl->RefreshOwnedBindlessTextureSlotsForCurrentLayouts();
            m_impl->bindless.Bind(vkCmd, m_currentFrame);

            const BindlessPushConstants taaPc{
                aaSourceTexIndex,
                m_impl->taaHistoryColorTexIndex,
                m_impl->viewportDepthTexIndex,
                m_impl->taaHistoryDepthTexIndex,
                PackTaaBlendParams(
                    m_impl->postProcessSettings.taaBaseBlend,
                    m_impl->postProcessSettings.taaMotionBlend),
                PackTaaStabilityParams(
                    m_impl->postProcessSettings.taaDepthRejection,
                    m_impl->postProcessSettings.taaSharpness),
                m_impl->taaHistoryValid ? 1u : 0u,
                0u
            };
            vkCmdPushConstants(
                vkCmd,
                m_impl->bindless.PipelineLayout(),
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                0,
                sizeof(BindlessPushConstants),
                &taaPc);
            vkCmdDraw(vkCmd, 3, 1, 0, 0);
            vkCmdEndRendering(vkCmd);
            m_impl->taaColorLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

            VkImageMemoryBarrier2 taaOutToTransfer{};
            taaOutToTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            taaOutToTransfer.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            taaOutToTransfer.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            taaOutToTransfer.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
            taaOutToTransfer.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
            taaOutToTransfer.oldLayout = m_impl->taaColorLayout;
            taaOutToTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            taaOutToTransfer.image = m_impl->taaColor.image;
            taaOutToTransfer.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

            VkImageMemoryBarrier2 taaHistToTransfer{};
            taaHistToTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            taaHistToTransfer.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
            taaHistToTransfer.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
            taaHistToTransfer.oldLayout = m_impl->taaHistoryColorLayout;
            taaHistToTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            taaHistToTransfer.image = m_impl->taaHistoryColor.image;
            taaHistToTransfer.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            if (m_impl->taaHistoryColorLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            {
                taaHistToTransfer.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                taaHistToTransfer.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            }
            else
            {
                taaHistToTransfer.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
                taaHistToTransfer.srcAccessMask = VK_ACCESS_2_NONE;
            }

            VkImageMemoryBarrier2 taaDepthToTransfer{};
            taaDepthToTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            taaDepthToTransfer.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
            taaDepthToTransfer.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
            taaDepthToTransfer.oldLayout = m_impl->viewportDepthLayout;
            taaDepthToTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            taaDepthToTransfer.image = m_impl->viewportDepth.image;
            taaDepthToTransfer.subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 };
            if (m_impl->viewportDepthLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            {
                taaDepthToTransfer.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                taaDepthToTransfer.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            }
            else if (m_impl->viewportDepthLayout == VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL)
            {
                taaDepthToTransfer.srcStageMask = VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
                taaDepthToTransfer.srcAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
            }
            else
            {
                taaDepthToTransfer.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
                taaDepthToTransfer.srcAccessMask = VK_ACCESS_2_NONE;
            }

            VkImageMemoryBarrier2 taaHistDepthToTransfer{};
            taaHistDepthToTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            taaHistDepthToTransfer.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
            taaHistDepthToTransfer.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
            taaHistDepthToTransfer.oldLayout = m_impl->taaHistoryDepthLayout;
            taaHistDepthToTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            taaHistDepthToTransfer.image = m_impl->taaHistoryDepth.image;
            taaHistDepthToTransfer.subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 };
            if (m_impl->taaHistoryDepthLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            {
                taaHistDepthToTransfer.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                taaHistDepthToTransfer.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            }
            else
            {
                taaHistDepthToTransfer.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
                taaHistDepthToTransfer.srcAccessMask = VK_ACCESS_2_NONE;
            }

            VkImageMemoryBarrier2 preCopyBarriers[] =
            {
                taaOutToTransfer,
                taaHistToTransfer,
                taaDepthToTransfer,
                taaHistDepthToTransfer
            };

            VkDependencyInfo preCopyDep{};
            preCopyDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            preCopyDep.imageMemoryBarrierCount = 4;
            preCopyDep.pImageMemoryBarriers = preCopyBarriers;
            vkCmdPipelineBarrier2(vkCmd, &preCopyDep);

            VkImageCopy colorCopy{};
            colorCopy.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
            colorCopy.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
            colorCopy.extent = { vpW, vpH, 1 };
            vkCmdCopyImage(
                vkCmd,
                m_impl->taaColor.image,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                m_impl->taaHistoryColor.image,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                1,
                &colorCopy);

            VkImageCopy depthCopy{};
            depthCopy.srcSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 };
            depthCopy.dstSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 };
            depthCopy.extent = { vpW, vpH, 1 };
            vkCmdCopyImage(
                vkCmd,
                m_impl->viewportDepth.image,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                m_impl->taaHistoryDepth.image,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                1,
                &depthCopy);

            VkImageMemoryBarrier2 taaHistToRead{};
            taaHistToRead.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            taaHistToRead.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
            taaHistToRead.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
            taaHistToRead.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            taaHistToRead.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            taaHistToRead.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            taaHistToRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            taaHistToRead.image = m_impl->taaHistoryColor.image;
            taaHistToRead.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

            VkImageMemoryBarrier2 taaHistDepthToRead{};
            taaHistDepthToRead.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            taaHistDepthToRead.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
            taaHistDepthToRead.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
            taaHistDepthToRead.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            taaHistDepthToRead.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            taaHistDepthToRead.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            taaHistDepthToRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            taaHistDepthToRead.image = m_impl->taaHistoryDepth.image;
            taaHistDepthToRead.subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 };

            VkImageMemoryBarrier2 taaColorBackToColor{};
            taaColorBackToColor.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            taaColorBackToColor.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
            taaColorBackToColor.srcAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
            taaColorBackToColor.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            taaColorBackToColor.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            taaColorBackToColor.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            taaColorBackToColor.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            taaColorBackToColor.image = m_impl->taaColor.image;
            taaColorBackToColor.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

            VkImageMemoryBarrier2 depthBackToRead{};
            depthBackToRead.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            depthBackToRead.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
            depthBackToRead.srcAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
            depthBackToRead.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            depthBackToRead.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            depthBackToRead.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            depthBackToRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            depthBackToRead.image = m_impl->viewportDepth.image;
            depthBackToRead.subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 };

            VkImageMemoryBarrier2 postCopyBarriers[] =
            {
                taaHistToRead,
                taaHistDepthToRead,
                taaColorBackToColor,
                depthBackToRead
            };

            VkDependencyInfo postCopyDep{};
            postCopyDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            postCopyDep.imageMemoryBarrierCount = 4;
            postCopyDep.pImageMemoryBarriers = postCopyBarriers;
            vkCmdPipelineBarrier2(vkCmd, &postCopyDep);

            m_impl->taaColorLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            m_impl->taaHistoryColorLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            m_impl->taaHistoryDepthLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            m_impl->viewportDepthLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            m_impl->taaHistoryValid = true;
        }

        if (runSmaa)
        {
            CPU_SCOPED_TIMER("SMAA");
            GPU_SCOPED_TIMER(vkCmd, "SMAA");
            const f32 smaaQualityScale = GetSmaaQualityScale(m_impl->postProcessSettings.antiAliasingMode);
            const f32 smaaEdgeThreshold = std::clamp(
                m_impl->postProcessSettings.smaaEdgeThreshold / smaaQualityScale,
                0.01f,
                0.50f);
            const f32 smaaSearchSteps = std::clamp(
                m_impl->postProcessSettings.smaaMaxSearchSteps * smaaQualityScale,
                1.0f,
                64.0f);

            VkImageMemoryBarrier2 colorToRead{};
            colorToRead.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            colorToRead.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            colorToRead.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            colorToRead.oldLayout = *aaSourceLayout;
            colorToRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            colorToRead.image = aaSourceImage;
            colorToRead.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            if (*aaSourceLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
            {
                colorToRead.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                colorToRead.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            }
            else if (*aaSourceLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            {
                colorToRead.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                colorToRead.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            }
            else
            {
                colorToRead.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
                colorToRead.srcAccessMask = VK_ACCESS_2_NONE;
            }

            VkDependencyInfo colorToReadDep{};
            colorToReadDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            colorToReadDep.imageMemoryBarrierCount = 1;
            colorToReadDep.pImageMemoryBarriers = &colorToRead;
            vkCmdPipelineBarrier2(vkCmd, &colorToReadDep);
            *aaSourceLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

            VkImageMemoryBarrier2 smaaEdgesToColor{};
            smaaEdgesToColor.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            smaaEdgesToColor.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            smaaEdgesToColor.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            smaaEdgesToColor.oldLayout = m_impl->smaaEdgesLayout;
            smaaEdgesToColor.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            smaaEdgesToColor.image = m_impl->smaaEdges.image;
            smaaEdgesToColor.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            if (m_impl->smaaEdgesLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            {
                smaaEdgesToColor.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                smaaEdgesToColor.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            }
            else
            {
                smaaEdgesToColor.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
                smaaEdgesToColor.srcAccessMask = VK_ACCESS_2_NONE;
            }

            VkDependencyInfo smaaEdgesToColorDep{};
            smaaEdgesToColorDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            smaaEdgesToColorDep.imageMemoryBarrierCount = 1;
            smaaEdgesToColorDep.pImageMemoryBarriers = &smaaEdgesToColor;
            vkCmdPipelineBarrier2(vkCmd, &smaaEdgesToColorDep);

            VkRenderingAttachmentInfo smaaEdgesAtt{};
            smaaEdgesAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            smaaEdgesAtt.imageView = m_impl->smaaEdges.view;
            smaaEdgesAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            smaaEdgesAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            smaaEdgesAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            smaaEdgesAtt.clearValue.color = {{ 0.0f, 0.0f, 0.0f, 0.0f }};

            VkRenderingInfo smaaEdgesInfo{};
            smaaEdgesInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
            smaaEdgesInfo.renderArea = { {0, 0}, {vpW, vpH} };
            smaaEdgesInfo.layerCount = 1;
            smaaEdgesInfo.colorAttachmentCount = 1;
            smaaEdgesInfo.pColorAttachments = &smaaEdgesAtt;

            vkCmdBeginRendering(vkCmd, &smaaEdgesInfo);
            VkViewport smaaViewport{ 0.0f, 0.0f, static_cast<f32>(vpW), static_cast<f32>(vpH), 0.0f, 1.0f };
            VkRect2D smaaScissor{ {0, 0}, {vpW, vpH} };
            vkCmdSetViewport(vkCmd, 0, 1, &smaaViewport);
            vkCmdSetScissor(vkCmd, 0, 1, &smaaScissor);
            vkCmdBindPipeline(vkCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_impl->smaaEdgePipeline.pipeline);
            m_impl->RefreshOwnedBindlessTextureSlotsForCurrentLayouts();
            m_impl->bindless.Bind(vkCmd, m_currentFrame);
            const BindlessPushConstants smaaEdgePc{
                aaSourceTexIndex,
                PackSmaaEdgeParams(smaaEdgeThreshold),
                m_impl->viewportDepthTexIndex
            };
            vkCmdPushConstants(
                vkCmd,
                m_impl->bindless.PipelineLayout(),
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                0,
                sizeof(BindlessPushConstants),
                &smaaEdgePc);
            vkCmdDraw(vkCmd, 3, 1, 0, 0);
            vkCmdEndRendering(vkCmd);
            m_impl->smaaEdgesLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

            VkImageMemoryBarrier2 smaaEdgesToRead{};
            smaaEdgesToRead.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            smaaEdgesToRead.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            smaaEdgesToRead.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            smaaEdgesToRead.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            smaaEdgesToRead.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            smaaEdgesToRead.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            smaaEdgesToRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            smaaEdgesToRead.image = m_impl->smaaEdges.image;
            smaaEdgesToRead.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

            VkDependencyInfo smaaEdgesToReadDep{};
            smaaEdgesToReadDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            smaaEdgesToReadDep.imageMemoryBarrierCount = 1;
            smaaEdgesToReadDep.pImageMemoryBarriers = &smaaEdgesToRead;
            vkCmdPipelineBarrier2(vkCmd, &smaaEdgesToReadDep);
            m_impl->smaaEdgesLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

            VkImageMemoryBarrier2 smaaBlendToColor{};
            smaaBlendToColor.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            smaaBlendToColor.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            smaaBlendToColor.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            smaaBlendToColor.oldLayout = m_impl->smaaBlendLayout;
            smaaBlendToColor.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            smaaBlendToColor.image = m_impl->smaaBlend.image;
            smaaBlendToColor.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            if (m_impl->smaaBlendLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            {
                smaaBlendToColor.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                smaaBlendToColor.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            }
            else
            {
                smaaBlendToColor.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
                smaaBlendToColor.srcAccessMask = VK_ACCESS_2_NONE;
            }

            VkDependencyInfo smaaBlendToColorDep{};
            smaaBlendToColorDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            smaaBlendToColorDep.imageMemoryBarrierCount = 1;
            smaaBlendToColorDep.pImageMemoryBarriers = &smaaBlendToColor;
            vkCmdPipelineBarrier2(vkCmd, &smaaBlendToColorDep);

            VkRenderingAttachmentInfo smaaBlendAtt{};
            smaaBlendAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            smaaBlendAtt.imageView = m_impl->smaaBlend.view;
            smaaBlendAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            smaaBlendAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            smaaBlendAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            smaaBlendAtt.clearValue.color = {{ 0.0f, 0.0f, 0.0f, 0.0f }};

            VkRenderingInfo smaaBlendInfo{};
            smaaBlendInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
            smaaBlendInfo.renderArea = { {0, 0}, {vpW, vpH} };
            smaaBlendInfo.layerCount = 1;
            smaaBlendInfo.colorAttachmentCount = 1;
            smaaBlendInfo.pColorAttachments = &smaaBlendAtt;

            vkCmdBeginRendering(vkCmd, &smaaBlendInfo);
            vkCmdSetViewport(vkCmd, 0, 1, &smaaViewport);
            vkCmdSetScissor(vkCmd, 0, 1, &smaaScissor);
            vkCmdBindPipeline(vkCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_impl->smaaBlendPipeline.pipeline);
            m_impl->RefreshOwnedBindlessTextureSlotsForCurrentLayouts();
            m_impl->bindless.Bind(vkCmd, m_currentFrame);
            const BindlessPushConstants smaaBlendPc{
                m_impl->smaaEdgesTexIndex,
                PackSmaaBlendParams(
                    smaaSearchSteps,
                    m_impl->postProcessSettings.smaaCornerRounding)
            };
            vkCmdPushConstants(
                vkCmd,
                m_impl->bindless.PipelineLayout(),
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                0,
                sizeof(BindlessPushConstants),
                &smaaBlendPc);
            vkCmdDraw(vkCmd, 3, 1, 0, 0);
            vkCmdEndRendering(vkCmd);
            m_impl->smaaBlendLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

            VkImageMemoryBarrier2 smaaBlendToRead{};
            smaaBlendToRead.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            smaaBlendToRead.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            smaaBlendToRead.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            smaaBlendToRead.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            smaaBlendToRead.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            smaaBlendToRead.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            smaaBlendToRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            smaaBlendToRead.image = m_impl->smaaBlend.image;
            smaaBlendToRead.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

            VkDependencyInfo smaaBlendToReadDep{};
            smaaBlendToReadDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            smaaBlendToReadDep.imageMemoryBarrierCount = 1;
            smaaBlendToReadDep.pImageMemoryBarriers = &smaaBlendToRead;
            vkCmdPipelineBarrier2(vkCmd, &smaaBlendToReadDep);
            m_impl->smaaBlendLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

            VkImageMemoryBarrier2 smaaToColor{};
            smaaToColor.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            smaaToColor.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            smaaToColor.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            smaaToColor.oldLayout = m_impl->smaaColorLayout;
            smaaToColor.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            smaaToColor.image = m_impl->smaaColor.image;
            smaaToColor.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            if (m_impl->smaaColorLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            {
                smaaToColor.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                smaaToColor.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            }
            else
            {
                smaaToColor.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
                smaaToColor.srcAccessMask = VK_ACCESS_2_NONE;
            }

            VkDependencyInfo smaaToColorDep{};
            smaaToColorDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            smaaToColorDep.imageMemoryBarrierCount = 1;
            smaaToColorDep.pImageMemoryBarriers = &smaaToColor;
            vkCmdPipelineBarrier2(vkCmd, &smaaToColorDep);

            VkRenderingAttachmentInfo smaaAtt{};
            smaaAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            smaaAtt.imageView = m_impl->smaaColor.view;
            smaaAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            smaaAtt.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            smaaAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

            VkRenderingInfo smaaInfo{};
            smaaInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
            smaaInfo.renderArea = { {0, 0}, {vpW, vpH} };
            smaaInfo.layerCount = 1;
            smaaInfo.colorAttachmentCount = 1;
            smaaInfo.pColorAttachments = &smaaAtt;

            vkCmdBeginRendering(vkCmd, &smaaInfo);
            vkCmdSetViewport(vkCmd, 0, 1, &smaaViewport);
            vkCmdSetScissor(vkCmd, 0, 1, &smaaScissor);
            vkCmdBindPipeline(vkCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_impl->smaaNeighborhoodPipeline.pipeline);
            m_impl->RefreshOwnedBindlessTextureSlotsForCurrentLayouts();
            m_impl->bindless.Bind(vkCmd, m_currentFrame);
            const BindlessPushConstants smaaPc{ aaSourceTexIndex, m_impl->smaaBlendTexIndex };
            vkCmdPushConstants(
                vkCmd,
                m_impl->bindless.PipelineLayout(),
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                0,
                sizeof(BindlessPushConstants),
                &smaaPc);
            vkCmdDraw(vkCmd, 3, 1, 0, 0);
            vkCmdEndRendering(vkCmd);
            m_impl->smaaColorLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        }

        u32 finalColorTexIndex = m_impl->viewportColorTexIndex;
        VkImage finalColorImage = m_impl->viewportColor.image;
        VkImageLayout* finalColorLayout = &m_impl->viewportColorLayout;
        if (runFxaa)
        {
            finalColorTexIndex = m_impl->fxaaTexIndex;
            finalColorImage = m_impl->fxaaColor.image;
            finalColorLayout = &m_impl->fxaaColorLayout;
        }
        else if (runTaa)
        {
            finalColorTexIndex = m_impl->taaTexIndex;
            finalColorImage = m_impl->taaColor.image;
            finalColorLayout = &m_impl->taaColorLayout;
        }
        else if (runSmaa)
        {
            finalColorTexIndex = m_impl->smaaTexIndex;
            finalColorImage = m_impl->smaaColor.image;
            finalColorLayout = &m_impl->smaaColorLayout;
        }

        if (canRunTonemap && finalColorTexIndex != kInvalidIndex)
        {
            VkImageMemoryBarrier2 sceneToRead{};
            sceneToRead.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            sceneToRead.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            sceneToRead.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            sceneToRead.oldLayout = *finalColorLayout;
            sceneToRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            sceneToRead.image = finalColorImage;
            sceneToRead.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            if (*finalColorLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
            {
                sceneToRead.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                sceneToRead.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            }
            else if (*finalColorLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            {
                sceneToRead.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                sceneToRead.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            }
            else
            {
                sceneToRead.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
                sceneToRead.srcAccessMask = VK_ACCESS_2_NONE;
            }

            VkImageMemoryBarrier2 tonemapToColor{};
            tonemapToColor.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            tonemapToColor.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            tonemapToColor.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            tonemapToColor.oldLayout = m_impl->tonemapColorLayout;
            tonemapToColor.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            tonemapToColor.image = m_impl->tonemapColor.image;
            tonemapToColor.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            if (m_impl->tonemapColorLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            {
                tonemapToColor.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                tonemapToColor.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            }
            else
            {
                tonemapToColor.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
                tonemapToColor.srcAccessMask = VK_ACCESS_2_NONE;
            }

            VkImageMemoryBarrier2 preTonemapBarriers[3]{};
            u32 preTonemapBarrierCount = 0;
            preTonemapBarriers[preTonemapBarrierCount++] = sceneToRead;
            preTonemapBarriers[preTonemapBarrierCount++] = tonemapToColor;

            if (bloomApplied)
            {
                VkImageMemoryBarrier2 bloomToRead{};
                bloomToRead.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
                bloomToRead.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                bloomToRead.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
                bloomToRead.oldLayout = m_impl->bloomColorLayout;
                bloomToRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                bloomToRead.image = m_impl->bloomColor.image;
                bloomToRead.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
                if (m_impl->bloomColorLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
                {
                    bloomToRead.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                    bloomToRead.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
                }
                else if (m_impl->bloomColorLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
                {
                    bloomToRead.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                    bloomToRead.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
                }
                else
                {
                    bloomToRead.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
                    bloomToRead.srcAccessMask = VK_ACCESS_2_NONE;
                }
                preTonemapBarriers[preTonemapBarrierCount++] = bloomToRead;
            }

            VkDependencyInfo preTonemapDep{};
            preTonemapDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            preTonemapDep.imageMemoryBarrierCount = preTonemapBarrierCount;
            preTonemapDep.pImageMemoryBarriers = preTonemapBarriers;
            vkCmdPipelineBarrier2(vkCmd, &preTonemapDep);

            *finalColorLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            m_impl->tonemapColorLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            if (bloomApplied)
            {
                m_impl->bloomColorLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            }

            VkRenderingAttachmentInfo tonemapAtt{};
            tonemapAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            tonemapAtt.imageView = m_impl->tonemapColor.view;
            tonemapAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            tonemapAtt.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            tonemapAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

            VkRenderingInfo tonemapInfo{};
            tonemapInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
            tonemapInfo.renderArea = { {0, 0}, {vpW, vpH} };
            tonemapInfo.layerCount = 1;
            tonemapInfo.colorAttachmentCount = 1;
            tonemapInfo.pColorAttachments = &tonemapAtt;

            vkCmdBeginRendering(vkCmd, &tonemapInfo);
            VkViewport tonemapViewport{ 0.0f, 0.0f, static_cast<f32>(vpW), static_cast<f32>(vpH), 0.0f, 1.0f };
            VkRect2D tonemapScissor{ {0, 0}, {vpW, vpH} };
            vkCmdSetViewport(vkCmd, 0, 1, &tonemapViewport);
            vkCmdSetScissor(vkCmd, 0, 1, &tonemapScissor);
            vkCmdBindPipeline(vkCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_impl->tonemapDisplayPipeline.pipeline);
            m_impl->RefreshOwnedBindlessTextureSlotsForCurrentLayouts();
            m_impl->bindless.Bind(vkCmd, m_currentFrame);

            const BindlessPushConstants tonemapPc{
                finalColorTexIndex,
                bloomApplied ? m_impl->bloomColorTexIndex : kInvalidIndex,
                PackFloatBits(bloomApplied ? m_impl->postProcessSettings.bloomIntensity : 0.0f)
            };
            vkCmdPushConstants(
                vkCmd,
                m_impl->bindless.PipelineLayout(),
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                0,
                sizeof(BindlessPushConstants),
                &tonemapPc);
            vkCmdDraw(vkCmd, 3, 1, 0, 0);
            vkCmdEndRendering(vkCmd);

            finalColorImage = m_impl->tonemapColor.image;
            finalColorLayout = &m_impl->tonemapColorLayout;
            *finalColorLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        }

        // Transition active scene color output to shader-read for ImGui::Image.
        VkImageMemoryBarrier2 postBarrier{};
        postBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        postBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        postBarrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        postBarrier.oldLayout     = *finalColorLayout;
        postBarrier.newLayout     = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        postBarrier.image         = finalColorImage;
        postBarrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

        if (*finalColorLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
        {
            postBarrier.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            postBarrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        }
        else if (*finalColorLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
        {
            postBarrier.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            postBarrier.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        }
        else
        {
            postBarrier.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
            postBarrier.srcAccessMask = VK_ACCESS_2_NONE;
        }

        VkDependencyInfo postDep{};
        postDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        postDep.imageMemoryBarrierCount = 1;
        postDep.pImageMemoryBarriers    = &postBarrier;
        vkCmdPipelineBarrier2(vkCmd, &postDep);

        *finalColorLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    else
    {
        const FGTextureId depthTex = m_impl->frameGraph.CreateTexture(
            FGTextureDesc{
                .width = 0,
                .height = 0,
                .format = Format::D32_Sfloat,
                .debugName = "BindlessSceneDepth"
            });

        m_impl->frameGraph.AddPass("BindlessScenePass",
            [this, depthTex](PassResources& res) -> FrameGraphBuilder::ExecuteFn
            {
                res.WriteColor(0, res.GetBackbuffer());
                res.WriteDepth(depthTex);
                return [this](CommandList& cmd)
                {
                    VkCommandBuffer vkCmd = static_cast<VkCommandBuffer>(
                        cmd.GetNativeCommandBuffer());
                    m_impl->RefreshOwnedBindlessTextureSlotsForCurrentLayouts();
            m_impl->bindless.Bind(vkCmd, m_currentFrame);

                    VkPipeline currentScenePipeline = VK_NULL_HANDLE;
                    u32 currentBoundMeshCacheIndex = kInvalidIndex;

                    for (u32 drawIndex = 0;
                        drawIndex < m_impl->sceneDrawCount;)
                    {
                        const auto& draw = m_impl->sceneDrawQueue[drawIndex];
                        GEN_ASSERT(draw.meshCacheIndex < m_impl->sceneMeshCacheCount,
                            "Invalid mesh cache index");
                        const auto& mesh =
                            m_impl->sceneMeshCache[draw.meshCacheIndex];
                        if (!mesh.valid) { ++drawIndex; continue; }

                        const bool useSkinnedPipeline = draw.enableSkinning && mesh.vertexStride >= kSkinnedVertexStride;
                        const bool useTerrainPipeline = draw.useTerrainPipeline && !useSkinnedPipeline;
                        const CachedPipeline* selectedPipeline = useTerrainPipeline
                            ? &m_impl->terrainPipeline
                            : (useSkinnedPipeline ? &m_impl->bindlessSkinnedPipeline : &m_impl->bindlessPipeline);
                        if (!useSkinnedPipeline && mesh.vertexStride != kBindlessVertexStride)
                        {
                            const Impl::StridePipelineEntry* variants = useTerrainPipeline
                                ? m_impl->terrainStridePipelines
                                : m_impl->bindlessStridePipelines;
                            const u32 variantCount = useTerrainPipeline
                                ? m_impl->terrainStridePipelineCount
                                : m_impl->bindlessStridePipelineCount;
                            for (u32 i = 0; i < variantCount; ++i)
                            {
                                const auto& variant = variants[i];
                                if (variant.valid && variant.vertexStride == mesh.vertexStride)
                                {
                                    selectedPipeline = &variant.pipeline;
                                    break;
                                }
                            }
                        }

                        if (selectedPipeline->pipeline != currentScenePipeline)
                        {
                            vkCmdBindPipeline(
                                vkCmd,
                                VK_PIPELINE_BIND_POINT_GRAPHICS,
                                selectedPipeline->pipeline);
                            currentScenePipeline = selectedPipeline->pipeline;
                        }

                        BindlessPushConstants pc{ drawIndex, drawIndex };
                        vkCmdPushConstants(
                            vkCmd,
                            m_impl->bindless.PipelineLayout(),
                            VK_SHADER_STAGE_VERTEX_BIT |
                                VK_SHADER_STAGE_FRAGMENT_BIT,
                            0, sizeof(BindlessPushConstants), &pc);

                        if (draw.meshCacheIndex != currentBoundMeshCacheIndex)
                        {
                            VkBuffer vertBuffer = mesh.vertexBuffer.buffer;
                            VkDeviceSize vertOffset = 0;
                            vkCmdBindVertexBuffers(
                                vkCmd, 0, 1, &vertBuffer, &vertOffset);
                            vkCmdBindIndexBuffer(vkCmd, mesh.indexBuffer.buffer,
                                0, VK_INDEX_TYPE_UINT32);
                            currentBoundMeshCacheIndex = draw.meshCacheIndex;
                        }

                        m_impl->RecordSceneDrawCommand();
                        vkCmdDrawIndexed(
                            vkCmd, draw.indexCount, 1, draw.indexOffset, 0, 0);
                        ++drawIndex;
                    }
                };
            });
    }

    {
        const u32 blasCount = m_impl->accelStructure.BLASCount();
        const u32 totalTriangles = m_impl->accelStructure.TotalBLASTriangles();

        Runtime::RayTracingStatsSnapshot rtStats{};
        rtStats.tlasInstances = rtTlasInstances;
        rtStats.blasCount = blasCount;
        rtStats.avgTrianglesPerBlas =
            (blasCount > 0) ? (static_cast<f32>(totalTriangles) / static_cast<f32>(blasCount)) : 0.0f;
        rtStats.maxTrianglesPerBlas = m_impl->accelStructure.MaxBLASTriangles();
        rtStats.rayQueriesPerFrame = rtRayQueriesPerFrame;
        rtStats.shadowRaysPerFrame = rtShadowRaysPerFrame;

        Runtime::ProfilerManager::Get().SetRayTracingStats(rtStats);
    }

    // Advance RT shadow sample history for next frame.
    m_impl->rtShadowPrevSampleViewProj = m_impl->rtShadowSampleViewProj;
    m_impl->rtShadowSampleViewProj = m_impl->viewProjection;

    bindlessStats.drawCalls = m_impl->frameSceneDrawCommandCount;
    bindlessStats.pipelineBindCount = m_impl->frameInstancedBatchCount;
    bindlessStats.vertexIndexBufferBindCount = m_impl->frameInstancedBatchCount;
    bindlessStats.materialLookupTimeMs = 0.0f;
    bindlessStats.descriptorLookupTimeMs = 0.0f;
    m_impl->lastFrameBindlessMeshStats = bindlessStats;
}

// ── ImGui Integration (Phase 11.7) ─────────────────────────────────────────

bool Renderer::InitializeImGui()
{
    GEN_ASSERT(m_isInitialized, "Renderer must be initialized before ImGui");
    GEN_ASSERT(m_impl != nullptr, "Renderer impl is null");

    if (m_impl->imguiInitialized)
    {
        return true;
    }

    auto& device    = m_impl->device;
    auto& swapchain = m_impl->swapchain;

    // Create a dedicated descriptor pool for ImGui.
    // Asset thumbnails/material previews can register hundreds of runtime textures,
    // so keep this comfortably above preview/cache ceilings.
    constexpr u32 kImGuiCombinedImageSamplerCapacity = 4096;
    constexpr u32 kImGuiAuxDescriptorCapacity = 512;
    VkDescriptorPoolSize poolSizes[] =
    {
        { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kImGuiCombinedImageSamplerCapacity },
        { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,          kImGuiAuxDescriptorCapacity },
        { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          kImGuiAuxDescriptorCapacity },
        { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,         kImGuiAuxDescriptorCapacity },
        { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         kImGuiAuxDescriptorCapacity },
    };

    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.flags         = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    poolInfo.maxSets       = kImGuiCombinedImageSamplerCapacity;
    poolInfo.poolSizeCount = static_cast<u32>(sizeof(poolSizes) / sizeof(poolSizes[0]));
    poolInfo.pPoolSizes    = poolSizes;

    VkResult result = vkCreateDescriptorPool(
        device.Device(), &poolInfo, nullptr, &m_impl->imguiDescriptorPool);

    if (result != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create ImGui descriptor pool (VkResult=%d)", static_cast<i32>(result));
        return false;
    }

    // Setup Dear ImGui context
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;

    const auto resolveFontPath = [](const char* relativePath) -> std::string
    {
        if (relativePath == nullptr || relativePath[0] == '\0')
        {
            return {};
        }

        std::filesystem::path relative(relativePath);
        if (std::filesystem::exists(relative))
        {
            return relative.string();
        }

        std::filesystem::path probe = std::filesystem::current_path();
        for (u32 i = 0; i < 10; ++i)
        {
            const std::filesystem::path candidate = probe / relative;
            if (std::filesystem::exists(candidate))
            {
                return candidate.string();
            }

            if (!probe.has_parent_path())
            {
                break;
            }
            probe = probe.parent_path();
        }

        return relative.string();
    };

    // Load Roboto Regular (falls back to built-in font if file is missing)
    const std::string baseFontPath = resolveFontPath("Fonts/Roboto-Regular.ttf");
    ImFont* roboto = io.Fonts->AddFontFromFileTTF(baseFontPath.c_str(), 15.0f);
    if (roboto)
    {
        io.FontDefault = roboto;
        GEN_LOG_INFO(Core::Log::Category::Renderer,
            "[ImGui] Loaded base font: %s",
            baseFontPath.c_str());
    }
    else
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer, "[ImGui] Fonts/Roboto-Regular.ttf not found — using built-in font");
    }

    static const ImWchar iconRanges[] = { 0xf000, 0xf3ff, 0 };
    ImFontConfig iconFontConfig{};
    iconFontConfig.MergeMode = true;
    iconFontConfig.PixelSnapH = true;

    std::string iconFontPath = resolveFontPath("assets/fonts/fa-solid-900.ttf");
    if (!std::filesystem::exists(iconFontPath))
    {
        iconFontPath = resolveFontPath("Fonts/fa-solid-900.ttf");
    }

    ImFont* iconFont = nullptr;
    if (!iconFontPath.empty() && std::filesystem::exists(iconFontPath))
    {
        iconFont = io.Fonts->AddFontFromFileTTF(
            iconFontPath.c_str(),
            15.0f,
            &iconFontConfig,
            iconRanges);
    }

    if (iconFont != nullptr)
    {
        GEN_LOG_INFO(Core::Log::Category::Renderer,
            "[ImGui] Merged icon font: %s",
            iconFontPath.c_str());
    }
    else
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "[ImGui] Font Awesome icon font not found at assets/fonts/fa-solid-900.ttf or Fonts/fa-solid-900.ttf");
    }

    // Setup GLFW backend
    GLFWwindow* window = m_impl->window;
    if (window == nullptr)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "No GLFW window available for ImGui initialization");
        return false;
    }

    ImGui_ImplGlfw_InitForVulkan(window, true);

    // Setup Vulkan backend
    ImGui_ImplVulkan_InitInfo initInfo{};
    initInfo.Instance        = device.Instance();
    initInfo.PhysicalDevice  = device.PhysicalDevice();
    initInfo.Device          = device.Device();
    initInfo.QueueFamily     = device.QueueFamilies().graphicsFamily;
    initInfo.Queue           = device.GraphicsQueue();
    initInfo.DescriptorPool  = m_impl->imguiDescriptorPool;
    initInfo.MinImageCount   = swapchain.ImageCount();
    initInfo.ImageCount      = swapchain.ImageCount();
    initInfo.MSAASamples     = VK_SAMPLE_COUNT_1_BIT;
    initInfo.UseDynamicRendering = true;

    // Dynamic rendering requires specifying color attachment format
    VkPipelineRenderingCreateInfoKHR dynamicRendering{};
    dynamicRendering.sType                   = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR;
    dynamicRendering.colorAttachmentCount    = 1;
    VkFormat colorFormat = swapchain.ImageFormat();
    dynamicRendering.pColorAttachmentFormats = &colorFormat;
    initInfo.PipelineRenderingCreateInfo     = dynamicRendering;

    ImGui_ImplVulkan_Init(&initInfo);

    // Apply Genesis style AFTER backend init (prevents backend from resetting colours)
    Genesis::SetGenesisStyle();

    // Upload fonts (includes Roboto if loaded above)
    ImGui_ImplVulkan_CreateFontsTexture();

    m_impl->imguiInitialized = true;
    GEN_LOG_INFO(Core::Log::Category::Renderer, "ImGui initialized (Phase 11.7)");
    return true;
}

void Renderer::ShutdownImGui()
{
    if (m_impl == nullptr || !m_impl->imguiInitialized)
    {
        return;
    }

    m_impl->device.WaitIdle();

    ImGui_ImplVulkan_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();

    if (m_impl->imguiDescriptorPool != VK_NULL_HANDLE)
    {
        vkDestroyDescriptorPool(
            m_impl->device.Device(), m_impl->imguiDescriptorPool, nullptr);
        m_impl->imguiDescriptorPool = VK_NULL_HANDLE;
    }

    m_impl->imguiInitialized = false;
    GEN_LOG_INFO(Core::Log::Category::Renderer, "ImGui shutdown");
}

void Renderer::ImGuiNewFrame()
{
    if (m_impl == nullptr || !m_impl->imguiInitialized) { return; }

    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();
}

void Renderer::ImGuiRenderPass()
{
    if (m_impl == nullptr || !m_impl->imguiInitialized) { return; }
    ZoneScopedN("ImGuiRender");
    CPU_SCOPED_TIMER("ImGui");

    ImGui::Render();
    ImDrawData* drawData = ImGui::GetDrawData();
    if (drawData == nullptr || drawData->TotalVtxCount == 0) { return; }

    m_impl->frameGraph.AddPass("ImGuiPass",
        [drawData](PassResources& res) -> FrameGraphBuilder::ExecuteFn
        {
            res.WriteColor(0, res.GetBackbuffer());
            return [drawData](CommandList& cmd)
            {
                VkCommandBuffer vkCmd = static_cast<VkCommandBuffer>(
                    cmd.GetNativeCommandBuffer());
                GPU_SCOPED_TIMER(vkCmd, "ImGui");

                ImGui_ImplVulkan_RenderDrawData(drawData, vkCmd);
            };
        });
}

// ── Offscreen Viewport (Phase 16.5) ─────────────────────────────────────────

bool Renderer::InitializeOffscreenViewport(u32 width, u32 height)
{
    GEN_ASSERT(m_isInitialized, "Renderer must be initialized first");
    if (m_impl->offscreenEnabled)
    {
        m_impl->WarnDeviceWaitIdleDuringFrame("InitializeOffscreenViewport/Reinit");
        vkDeviceWaitIdle(m_impl->device.Device());
        m_impl->DestroyOffscreenViewportResources(false);
    }

    m_impl->viewportWidth  = (width  > 0) ? width  : 256;
    m_impl->viewportHeight = (height > 0) ? height : 256;

    auto& mem    = m_impl->memory;
    auto& device = m_impl->device;
    const u32 w = m_impl->viewportWidth;
    const u32 h = m_impl->viewportHeight;

    const VkExtent3D extent{w, h, 1};

    m_impl->viewportColor = mem.CreateImage(
        extent,
        kSceneHdrFormat,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);

    if (m_impl->viewportColor.image == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create offscreen viewport color image");
        return false;
    }

    m_impl->viewportColor.view = mem.CreateImageView(
        m_impl->viewportColor.image,
        kSceneHdrFormat,
        VK_IMAGE_ASPECT_COLOR_BIT);

    m_impl->refractionSceneColor = mem.CreateImage(
        extent,
        kSceneHdrFormat,
        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    if (m_impl->refractionSceneColor.image == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create refraction scene snapshot image");
        return false;
    }

    m_impl->refractionSceneColor.view = mem.CreateImageView(
        m_impl->refractionSceneColor.image,
        kSceneHdrFormat,
        VK_IMAGE_ASPECT_COLOR_BIT);

    m_impl->viewportDepth = mem.CreateImage(
        extent,
        VK_FORMAT_D32_SFLOAT,
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);

    if (m_impl->viewportDepth.image == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create offscreen viewport depth image");
        return false;
    }

    m_impl->viewportDepth.view = mem.CreateImageView(
        m_impl->viewportDepth.image,
        VK_FORMAT_D32_SFLOAT,
        VK_IMAGE_ASPECT_DEPTH_BIT);

    m_impl->gbufferAlbedoAo = mem.CreateImage(
        extent,
        VK_FORMAT_R8G8B8A8_UNORM,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    if (m_impl->gbufferAlbedoAo.image == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create GBuffer albedo/AO image");
        return false;
    }
    m_impl->gbufferAlbedoAo.view = mem.CreateImageView(
        m_impl->gbufferAlbedoAo.image,
        VK_FORMAT_R8G8B8A8_UNORM,
        VK_IMAGE_ASPECT_COLOR_BIT);

    m_impl->gbufferNormal = mem.CreateImage(
        extent,
        VK_FORMAT_R8G8B8A8_UNORM,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    if (m_impl->gbufferNormal.image == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create GBuffer normal image");
        return false;
    }
    m_impl->gbufferNormal.view = mem.CreateImageView(
        m_impl->gbufferNormal.image,
        VK_FORMAT_R8G8B8A8_UNORM,
        VK_IMAGE_ASPECT_COLOR_BIT);

    m_impl->gbufferMetallic = mem.CreateImage(
        extent,
        VK_FORMAT_R8_UNORM,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    if (m_impl->gbufferMetallic.image == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create GBuffer metallic image");
        return false;
    }
    m_impl->gbufferMetallic.view = mem.CreateImageView(
        m_impl->gbufferMetallic.image,
        VK_FORMAT_R8_UNORM,
        VK_IMAGE_ASPECT_COLOR_BIT);

    m_impl->gbufferRoughness = mem.CreateImage(
        extent,
        VK_FORMAT_R8_UNORM,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    if (m_impl->gbufferRoughness.image == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create GBuffer roughness image");
        return false;
    }
    m_impl->gbufferRoughness.view = mem.CreateImageView(
        m_impl->gbufferRoughness.image,
        VK_FORMAT_R8_UNORM,
        VK_IMAGE_ASPECT_COLOR_BIT);

    m_impl->gbufferEmissive = mem.CreateImage(
        extent,
        VK_FORMAT_R8G8B8A8_UNORM,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    if (m_impl->gbufferEmissive.image == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create GBuffer emissive image");
        return false;
    }
    m_impl->gbufferEmissive.view = mem.CreateImageView(
        m_impl->gbufferEmissive.image,
        VK_FORMAT_R8G8B8A8_UNORM,
        VK_IMAGE_ASPECT_COLOR_BIT);

    m_impl->gbufferMaterialMeta = mem.CreateImage(
        extent,
        VK_FORMAT_R8G8_UNORM,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    if (m_impl->gbufferMaterialMeta.image == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create GBuffer material metadata image");
        return false;
    }
    m_impl->gbufferMaterialMeta.view = mem.CreateImageView(
        m_impl->gbufferMaterialMeta.image,
        VK_FORMAT_R8G8_UNORM,
        VK_IMAGE_ASPECT_COLOR_BIT);

    if (m_impl->gbufferSampleCount != VK_SAMPLE_COUNT_1_BIT)
    {
        const VkImageUsageFlags msaaColorUsage =
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
        const VkImageUsageFlags msaaDepthUsage =
            VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        const VkImageUsageFlags msaaResolveColorUsage =
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;

        m_impl->viewportDepthMsaa = mem.CreateImage(
            extent,
            VK_FORMAT_D32_SFLOAT,
            msaaDepthUsage,
            1,
            m_impl->gbufferSampleCount);
        m_impl->viewportDepthMsaa.view = mem.CreateImageView(
            m_impl->viewportDepthMsaa.image,
            VK_FORMAT_D32_SFLOAT,
            VK_IMAGE_ASPECT_DEPTH_BIT);

        m_impl->gbufferAlbedoAoMsaa = mem.CreateImage(
            extent,
            VK_FORMAT_R8G8B8A8_UNORM,
            msaaColorUsage,
            1,
            m_impl->gbufferSampleCount);
        m_impl->gbufferAlbedoAoMsaa.view = mem.CreateImageView(
            m_impl->gbufferAlbedoAoMsaa.image,
            VK_FORMAT_R8G8B8A8_UNORM,
            VK_IMAGE_ASPECT_COLOR_BIT);

        m_impl->gbufferNormalMsaa = mem.CreateImage(
            extent,
            VK_FORMAT_R8G8B8A8_UNORM,
            msaaResolveColorUsage,
            1,
            m_impl->gbufferSampleCount);
        m_impl->gbufferNormalMsaa.view = mem.CreateImageView(
            m_impl->gbufferNormalMsaa.image,
            VK_FORMAT_R8G8B8A8_UNORM,
            VK_IMAGE_ASPECT_COLOR_BIT);

        m_impl->gbufferMetallicMsaa = mem.CreateImage(
            extent,
            VK_FORMAT_R8_UNORM,
            msaaColorUsage,
            1,
            m_impl->gbufferSampleCount);
        m_impl->gbufferMetallicMsaa.view = mem.CreateImageView(
            m_impl->gbufferMetallicMsaa.image,
            VK_FORMAT_R8_UNORM,
            VK_IMAGE_ASPECT_COLOR_BIT);

        m_impl->gbufferRoughnessMsaa = mem.CreateImage(
            extent,
            VK_FORMAT_R8_UNORM,
            msaaColorUsage,
            1,
            m_impl->gbufferSampleCount);
        m_impl->gbufferRoughnessMsaa.view = mem.CreateImageView(
            m_impl->gbufferRoughnessMsaa.image,
            VK_FORMAT_R8_UNORM,
            VK_IMAGE_ASPECT_COLOR_BIT);

        m_impl->gbufferEmissiveMsaa = mem.CreateImage(
            extent,
            VK_FORMAT_R8G8B8A8_UNORM,
            msaaColorUsage,
            1,
            m_impl->gbufferSampleCount);
        m_impl->gbufferEmissiveMsaa.view = mem.CreateImageView(
            m_impl->gbufferEmissiveMsaa.image,
            VK_FORMAT_R8G8B8A8_UNORM,
            VK_IMAGE_ASPECT_COLOR_BIT);

        m_impl->gbufferMaterialMetaMsaa = mem.CreateImage(
            extent,
            VK_FORMAT_R8G8_UNORM,
            msaaResolveColorUsage,
            1,
            m_impl->gbufferSampleCount);
        m_impl->gbufferMaterialMetaMsaa.view = mem.CreateImageView(
            m_impl->gbufferMaterialMetaMsaa.image,
            VK_FORMAT_R8G8_UNORM,
            VK_IMAGE_ASPECT_COLOR_BIT);

        const bool msaaCreateFailed =
            m_impl->viewportDepthMsaa.image == VK_NULL_HANDLE ||
            m_impl->gbufferAlbedoAoMsaa.image == VK_NULL_HANDLE ||
            m_impl->gbufferNormalMsaa.image == VK_NULL_HANDLE ||
            m_impl->gbufferMetallicMsaa.image == VK_NULL_HANDLE ||
            m_impl->gbufferRoughnessMsaa.image == VK_NULL_HANDLE ||
            m_impl->gbufferEmissiveMsaa.image == VK_NULL_HANDLE ||
            m_impl->gbufferMaterialMetaMsaa.image == VK_NULL_HANDLE;

        if (msaaCreateFailed)
        {
            GEN_LOG_ERROR(Core::Log::Category::Renderer,
                "Failed to create multisampled GBuffer attachments");
            return false;
        }

        m_impl->gbufferMsaaAttachmentsInitialized = false;
    }
    else
    {
        m_impl->gbufferMsaaAttachmentsInitialized = false;
    }

    m_impl->depthDebug = mem.CreateImage(
        extent,
        VK_FORMAT_R8_UNORM,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    if (m_impl->depthDebug.image == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create depth debug image");
        return false;
    }
    m_impl->depthDebug.view = mem.CreateImageView(
        m_impl->depthDebug.image,
        VK_FORMAT_R8_UNORM,
        VK_IMAGE_ASPECT_COLOR_BIT);

    m_impl->ssaoWidth = std::max(1u, w / 2u);
    m_impl->ssaoHeight = std::max(1u, h / 2u);
    const VkExtent3D ssaoExtent{ m_impl->ssaoWidth, m_impl->ssaoHeight, 1 };

    m_impl->ssaoRaw = mem.CreateImage(
        ssaoExtent,
        VK_FORMAT_R8_UNORM,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    if (m_impl->ssaoRaw.image == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create SSAO raw image");
        return false;
    }
    m_impl->ssaoRaw.view = mem.CreateImageView(
        m_impl->ssaoRaw.image,
        VK_FORMAT_R8_UNORM,
        VK_IMAGE_ASPECT_COLOR_BIT);

    m_impl->ssaoBlur = mem.CreateImage(
        ssaoExtent,
        VK_FORMAT_R8_UNORM,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    if (m_impl->ssaoBlur.image == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create SSAO blur image");
        return false;
    }
    m_impl->ssaoBlur.view = mem.CreateImageView(
        m_impl->ssaoBlur.image,
        VK_FORMAT_R8_UNORM,
        VK_IMAGE_ASPECT_COLOR_BIT);

    m_impl->bloomDebug = mem.CreateImage(
        extent,
        kSceneHdrFormat,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    if (m_impl->bloomDebug.image == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create Bloom debug image");
        return false;
    }
    m_impl->bloomDebug.view = mem.CreateImageView(
        m_impl->bloomDebug.image,
        kSceneHdrFormat,
        VK_IMAGE_ASPECT_COLOR_BIT);

    m_impl->bloomColor = mem.CreateImage(
        extent,
        kSceneHdrFormat,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    if (m_impl->bloomColor.image == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create Bloom composite image");
        return false;
    }
    m_impl->bloomColor.view = mem.CreateImageView(
        m_impl->bloomColor.image,
        kSceneHdrFormat,
        VK_IMAGE_ASPECT_COLOR_BIT);

    m_impl->tonemapColor = mem.CreateImage(
        extent,
        kDisplayLdrFormat,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    if (m_impl->tonemapColor.image == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create tonemap output image");
        return false;
    }
    m_impl->tonemapColor.view = mem.CreateImageView(
        m_impl->tonemapColor.image,
        kDisplayLdrFormat,
        VK_IMAGE_ASPECT_COLOR_BIT);

    m_impl->taaColor = mem.CreateImage(
        extent,
        kSceneHdrFormat,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    if (m_impl->taaColor.image == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create TAA resolve image");
        return false;
    }
    m_impl->taaColor.view = mem.CreateImageView(
        m_impl->taaColor.image,
        kSceneHdrFormat,
        VK_IMAGE_ASPECT_COLOR_BIT);

    m_impl->taaHistoryColor = mem.CreateImage(
        extent,
        kSceneHdrFormat,
        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    if (m_impl->taaHistoryColor.image == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create TAA history color image");
        return false;
    }
    m_impl->taaHistoryColor.view = mem.CreateImageView(
        m_impl->taaHistoryColor.image,
        kSceneHdrFormat,
        VK_IMAGE_ASPECT_COLOR_BIT);

    m_impl->taaHistoryDepth = mem.CreateImage(
        extent,
        VK_FORMAT_D32_SFLOAT,
        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    if (m_impl->taaHistoryDepth.image == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create TAA history depth image");
        return false;
    }
    m_impl->taaHistoryDepth.view = mem.CreateImageView(
        m_impl->taaHistoryDepth.image,
        VK_FORMAT_D32_SFLOAT,
        VK_IMAGE_ASPECT_DEPTH_BIT);

    m_impl->smaaEdges = mem.CreateImage(
        extent,
        VK_FORMAT_R8G8_UNORM,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    if (m_impl->smaaEdges.image == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create SMAA edge image");
        return false;
    }
    m_impl->smaaEdges.view = mem.CreateImageView(
        m_impl->smaaEdges.image,
        VK_FORMAT_R8G8_UNORM,
        VK_IMAGE_ASPECT_COLOR_BIT);

    m_impl->smaaBlend = mem.CreateImage(
        extent,
        VK_FORMAT_R8G8B8A8_UNORM,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    if (m_impl->smaaBlend.image == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create SMAA blend image");
        return false;
    }
    m_impl->smaaBlend.view = mem.CreateImageView(
        m_impl->smaaBlend.image,
        VK_FORMAT_R8G8B8A8_UNORM,
        VK_IMAGE_ASPECT_COLOR_BIT);

    m_impl->fxaaColor = mem.CreateImage(
        extent,
        kSceneHdrFormat,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    if (m_impl->fxaaColor.image == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create FXAA intermediate image");
        return false;
    }
    m_impl->fxaaColor.view = mem.CreateImageView(
        m_impl->fxaaColor.image,
        kSceneHdrFormat,
        VK_IMAGE_ASPECT_COLOR_BIT);

    m_impl->smaaColor = mem.CreateImage(
        extent,
        kSceneHdrFormat,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    if (m_impl->smaaColor.image == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create SMAA intermediate image");
        return false;
    }
    m_impl->smaaColor.view = mem.CreateImageView(
        m_impl->smaaColor.image,
        kSceneHdrFormat,
        VK_IMAGE_ASPECT_COLOR_BIT);

    m_impl->selectionPickWidth = std::max(1u, w / 2u);
    m_impl->selectionPickHeight = std::max(1u, h / 2u);

    m_impl->selectionPickColor = mem.CreateImage(
        VkExtent3D{ m_impl->selectionPickWidth, m_impl->selectionPickHeight, 1 },
        VK_FORMAT_R8G8B8A8_UNORM,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    if (m_impl->selectionPickColor.image == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create editor selection pick image");
        return false;
    }

    m_impl->selectionPickColor.view = mem.CreateImageView(
        m_impl->selectionPickColor.image,
        VK_FORMAT_R8G8B8A8_UNORM,
        VK_IMAGE_ASPECT_COLOR_BIT);

    m_impl->selectionPickDepth = mem.CreateImage(
        VkExtent3D{ m_impl->selectionPickWidth, m_impl->selectionPickHeight, 1 },
        VK_FORMAT_D32_SFLOAT,
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
    if (m_impl->selectionPickDepth.image == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create editor selection pick depth image");
        return false;
    }

    m_impl->selectionPickDepth.view = mem.CreateImageView(
        m_impl->selectionPickDepth.image,
        VK_FORMAT_D32_SFLOAT,
        VK_IMAGE_ASPECT_DEPTH_BIT);

    m_impl->selectionMask = mem.CreateImage(
        extent,
        VK_FORMAT_R8_UNORM,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    if (m_impl->selectionMask.image == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create editor selection mask image");
        return false;
    }

    m_impl->selectionMask.view = mem.CreateImageView(
        m_impl->selectionMask.image,
        VK_FORMAT_R8_UNORM,
        VK_IMAGE_ASPECT_COLOR_BIT);

    m_impl->selectionEdge = mem.CreateImage(
        extent,
        VK_FORMAT_R8_UNORM,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    if (m_impl->selectionEdge.image == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create editor selection edge image");
        return false;
    }

    m_impl->selectionEdge.view = mem.CreateImageView(
        m_impl->selectionEdge.image,
        VK_FORMAT_R8_UNORM,
        VK_IMAGE_ASPECT_COLOR_BIT);

    // Initialize TAA resources to shader-read so descriptor layouts always match
    // before first use (including first frame after resize/recreate).
    {
        vkResetCommandPool(device.Device(), m_impl->uploadCommandPool, 0);

        VkCommandBufferAllocateInfo allocInfo{};
        allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocInfo.commandPool = m_impl->uploadCommandPool;
        allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocInfo.commandBufferCount = 1;

        VkCommandBuffer uploadCmd = VK_NULL_HANDLE;
        if (vkAllocateCommandBuffers(device.Device(), &allocInfo, &uploadCmd) != VK_SUCCESS)
        {
            GEN_LOG_ERROR(Core::Log::Category::Renderer,
                "Failed to allocate TAA layout init command buffer");
            return false;
        }

        VkCommandBufferBeginInfo beginInfo{};
        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (vkBeginCommandBuffer(uploadCmd, &beginInfo) != VK_SUCCESS)
        {
            vkFreeCommandBuffers(device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
            GEN_LOG_ERROR(Core::Log::Category::Renderer,
                "Failed to begin TAA layout init command buffer");
            return false;
        }

        VulkanMemory::TransitionImageLayout(
            uploadCmd,
            m_impl->taaColor.image,
            VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_2_NONE,
            0,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
            VK_IMAGE_ASPECT_COLOR_BIT);

        VulkanMemory::TransitionImageLayout(
            uploadCmd,
            m_impl->taaHistoryColor.image,
            VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_2_NONE,
            0,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
            VK_IMAGE_ASPECT_COLOR_BIT);

        VulkanMemory::TransitionImageLayout(
            uploadCmd,
            m_impl->taaHistoryDepth.image,
            VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_2_NONE,
            0,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
            VK_IMAGE_ASPECT_DEPTH_BIT);

        if (vkEndCommandBuffer(uploadCmd) != VK_SUCCESS)
        {
            vkFreeCommandBuffers(device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
            GEN_LOG_ERROR(Core::Log::Category::Renderer,
                "Failed to end TAA layout init command buffer");
            return false;
        }

        VkSubmitInfo submitInfo{};
        submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submitInfo.commandBufferCount = 1;
        submitInfo.pCommandBuffers = &uploadCmd;

        if (vkQueueSubmit(device.GraphicsQueue(), 1, &submitInfo, VK_NULL_HANDLE) != VK_SUCCESS)
        {
            vkFreeCommandBuffers(device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
            GEN_LOG_ERROR(Core::Log::Category::Renderer,
                "Failed to submit TAA layout init command buffer");
            return false;
        }

        m_impl->WarnQueueWaitIdleDuringFrame("InitializeOffscreenViewport/TAAInit");
        vkQueueWaitIdle(device.GraphicsQueue());
        vkFreeCommandBuffers(device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
    }

    VkSamplerCreateInfo samplerInfo{};
    samplerInfo.sType        = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    samplerInfo.magFilter    = VK_FILTER_LINEAR;
    samplerInfo.minFilter    = VK_FILTER_LINEAR;
    samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;

    if (vkCreateSampler(device.Device(), &samplerInfo, nullptr,
                         &m_impl->viewportSampler) != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create viewport sampler");
        return false;
    }

    m_impl->viewportImGuiDesc = ImGui_ImplVulkan_AddTexture(
        m_impl->viewportSampler,
        m_impl->viewportColor.view,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    m_impl->viewportDepthImGuiDesc = ImGui_ImplVulkan_AddTexture(
        m_impl->viewportSampler,
        m_impl->viewportDepth.view,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    m_impl->gbufferAlbedoAoImGuiDesc = ImGui_ImplVulkan_AddTexture(
        m_impl->viewportSampler,
        m_impl->gbufferAlbedoAo.view,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    m_impl->gbufferNormalImGuiDesc = ImGui_ImplVulkan_AddTexture(
        m_impl->viewportSampler,
        m_impl->gbufferNormal.view,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    m_impl->gbufferMetallicImGuiDesc = ImGui_ImplVulkan_AddTexture(
        m_impl->viewportSampler,
        m_impl->gbufferMetallic.view,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    m_impl->gbufferRoughnessImGuiDesc = ImGui_ImplVulkan_AddTexture(
        m_impl->viewportSampler,
        m_impl->gbufferRoughness.view,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    m_impl->gbufferEmissiveImGuiDesc = ImGui_ImplVulkan_AddTexture(
        m_impl->viewportSampler,
        m_impl->gbufferEmissive.view,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    m_impl->depthDebugImGuiDesc = ImGui_ImplVulkan_AddTexture(
        m_impl->viewportSampler,
        m_impl->depthDebug.view,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    m_impl->ssaoRawImGuiDesc = ImGui_ImplVulkan_AddTexture(
        m_impl->viewportSampler,
        m_impl->ssaoRaw.view,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    m_impl->ssaoBlurImGuiDesc = ImGui_ImplVulkan_AddTexture(
        m_impl->viewportSampler,
        m_impl->ssaoBlur.view,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    m_impl->bloomDebugImGuiDesc = ImGui_ImplVulkan_AddTexture(
        m_impl->viewportSampler,
        m_impl->bloomDebug.view,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    m_impl->bloomColorImGuiDesc = ImGui_ImplVulkan_AddTexture(
        m_impl->viewportSampler,
        m_impl->bloomColor.view,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    m_impl->tonemapImGuiDesc = ImGui_ImplVulkan_AddTexture(
        m_impl->viewportSampler,
        m_impl->tonemapColor.view,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    m_impl->fxaaImGuiDesc = ImGui_ImplVulkan_AddTexture(
        m_impl->viewportSampler,
        m_impl->fxaaColor.view,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    m_impl->taaImGuiDesc = ImGui_ImplVulkan_AddTexture(
        m_impl->viewportSampler,
        m_impl->taaColor.view,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    m_impl->smaaImGuiDesc = ImGui_ImplVulkan_AddTexture(
        m_impl->viewportSampler,
        m_impl->smaaColor.view,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    m_impl->selectionPickImGuiDesc = ImGui_ImplVulkan_AddTexture(
        m_impl->viewportSampler,
        m_impl->selectionPickColor.view,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    m_impl->selectionMaskImGuiDesc = ImGui_ImplVulkan_AddTexture(
        m_impl->viewportSampler,
        m_impl->selectionMask.view,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    m_impl->selectionEdgeImGuiDesc = ImGui_ImplVulkan_AddTexture(
        m_impl->viewportSampler,
        m_impl->selectionEdge.view,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    for (u32 frameIndex = 0; frameIndex < kMaxFramesInFlight; ++frameIndex)
    {
        if (m_impl->selectionPickReadback[frameIndex].buffer.buffer == VK_NULL_HANDLE)
        {
            m_impl->selectionPickReadback[frameIndex].buffer = mem.CreateBuffer(
                4,
                VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                MemoryLocation::HostCoherent);
        }
    }

    m_impl->viewportColorLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    m_impl->viewportDepthLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    m_impl->gbufferAlbedoAoLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    m_impl->gbufferNormalLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    m_impl->gbufferMetallicLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    m_impl->gbufferRoughnessLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    m_impl->gbufferEmissiveLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    m_impl->gbufferMaterialMetaLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    m_impl->depthDebugLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    m_impl->ssaoRawLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    m_impl->ssaoBlurLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    m_impl->bloomDebugLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    m_impl->bloomColorLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    m_impl->refractionSceneColorLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    m_impl->taaColorLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    m_impl->taaHistoryColorLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    m_impl->taaHistoryDepthLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    m_impl->smaaEdgesLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    m_impl->smaaBlendLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    m_impl->fxaaColorLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    m_impl->smaaColorLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    m_impl->selectionPickColorLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    m_impl->selectionPickDepthLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    m_impl->selectionMaskLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    m_impl->selectionEdgeLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    m_impl->offscreenEnabled = true;

    const Impl::OwnedBindlessTextureBinding bindlessBindings[] =
    {
        { "viewportColor", &m_impl->viewportColorTexIndex, m_impl->viewportColor.view, m_impl->viewportSampler, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { "viewportDepth", &m_impl->viewportDepthTexIndex, m_impl->viewportDepth.view, m_impl->viewportSampler, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { "gbufferAlbedoAo", &m_impl->gbufferAlbedoAoTexIndex, m_impl->gbufferAlbedoAo.view, m_impl->viewportSampler, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { "gbufferNormal", &m_impl->gbufferNormalTexIndex, m_impl->gbufferNormal.view, m_impl->viewportSampler, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { "gbufferMetallic", &m_impl->gbufferMetallicTexIndex, m_impl->gbufferMetallic.view, m_impl->viewportSampler, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { "gbufferRoughness", &m_impl->gbufferRoughnessTexIndex, m_impl->gbufferRoughness.view, m_impl->viewportSampler, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { "gbufferEmissive", &m_impl->gbufferEmissiveTexIndex, m_impl->gbufferEmissive.view, m_impl->viewportSampler, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { "gbufferMaterialMeta", &m_impl->gbufferMaterialMetaTexIndex, m_impl->gbufferMaterialMeta.view, m_impl->viewportSampler, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { "depthDebug", &m_impl->depthDebugTexIndex, m_impl->depthDebug.view, m_impl->viewportSampler, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { "ssaoRaw", &m_impl->ssaoRawTexIndex, m_impl->ssaoRaw.view, m_impl->viewportSampler, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { "ssaoBlur", &m_impl->ssaoBlurTexIndex, m_impl->ssaoBlur.view, m_impl->viewportSampler, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { "bloomDebug", &m_impl->bloomDebugTexIndex, m_impl->bloomDebug.view, m_impl->viewportSampler, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { "bloomColor", &m_impl->bloomColorTexIndex, m_impl->bloomColor.view, m_impl->viewportSampler, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { "refractionSceneColor", &m_impl->refractionSceneColorTexIndex, m_impl->refractionSceneColor.view, m_impl->viewportSampler, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { "fxaaColor", &m_impl->fxaaTexIndex, m_impl->fxaaColor.view, m_impl->viewportSampler, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { "taaColor", &m_impl->taaTexIndex, m_impl->taaColor.view, m_impl->viewportSampler, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { "smaaColor", &m_impl->smaaTexIndex, m_impl->smaaColor.view, m_impl->viewportSampler, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { "taaHistoryColor", &m_impl->taaHistoryColorTexIndex, m_impl->taaHistoryColor.view, m_impl->viewportSampler, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { "taaHistoryDepth", &m_impl->taaHistoryDepthTexIndex, m_impl->taaHistoryDepth.view, m_impl->viewportSampler, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { "smaaEdges", &m_impl->smaaEdgesTexIndex, m_impl->smaaEdges.view, m_impl->viewportSampler, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { "smaaBlend", &m_impl->smaaBlendTexIndex, m_impl->smaaBlend.view, m_impl->viewportSampler, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { "selectionMask", &m_impl->selectionMaskTexIndex, m_impl->selectionMask.view, m_impl->viewportSampler, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { "selectionEdge", &m_impl->selectionEdgeTexIndex, m_impl->selectionEdge.view, m_impl->viewportSampler, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
    };

    if (!m_impl->RegisterOrUpdateBindlessTextureSlots(
            bindlessBindings,
            static_cast<u32>(sizeof(bindlessBindings) / sizeof(bindlessBindings[0]))))
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to refresh offscreen bindless texture slots");
        return false;
    }

    if (m_impl->gbufferSampleCount != VK_SAMPLE_COUNT_1_BIT && m_impl->deferredMsaaResolveReady)
    {
        if (!m_impl->UpdateDeferredMsaaResolveDescriptors())
        {
            GEN_LOG_ERROR(Core::Log::Category::Renderer,
                "Failed to update deferred MSAA resolve descriptors after offscreen viewport initialization");
            return false;
        }
    }

    // Keep RT shadow resources in sync with the editor/offscreen viewport size.
    if (m_impl->rtShadowReady)
    {
        m_impl->rtShadows.Resize(w, h);

        if (m_impl->shadowDenoiser.IsReady())
        {
            m_impl->shadowDenoiser.Resize(
                m_impl->rtShadows.ShadowWidth(),
                m_impl->rtShadows.ShadowHeight());
        }

        const bool enableRTDenoiser =
            m_impl->shadowDenoiser.IsReady() &&
            (m_impl->rtShadowFeatureToggles.enableSpatialFilter ||
             m_impl->rtShadowFeatureToggles.enableTemporalAccumulation);

        VkImageView rtShadowView = enableRTDenoiser
            ? m_impl->shadowDenoiser.DenoisedView()
            : m_impl->rtShadows.ShadowMaskView();

        if (!m_impl->RegisterOrUpdateBindlessTextureSlot(
                m_impl->rtShadowTexIndex,
                rtShadowView,
                m_impl->rtShadowSampler,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                "rtShadow"))
        {
            GEN_LOG_WARN(Core::Log::Category::Renderer,
                "[RT Shadow] Failed to re-register RT shadow texture after viewport resize; keeping previous texture binding");
        }
    }

    m_impl->taaHistoryValid = false;

    GEN_LOG_INFO(Core::Log::Category::Renderer,
        "Offscreen viewport initialized (%ux%u)", w, h);
    return true;
}

void Renderer::ShutdownOffscreenViewport()
{
    if (!m_impl || !m_impl->offscreenEnabled) { return; }

    m_impl->WarnDeviceWaitIdleDuringFrame("ShutdownOffscreenViewport");
    vkDeviceWaitIdle(m_impl->device.Device());
    m_impl->DestroyOffscreenViewportResources(true);
}

void Renderer::ResizeOffscreenViewport(u32 width, u32 height)
{
    if (!m_impl || !m_impl->offscreenEnabled) { return; }
    if (width == 0 || height == 0) { return; }
    if (width == m_impl->viewportWidth && height == m_impl->viewportHeight) { return; }

    static_cast<void>(InitializeOffscreenViewport(width, height));
}

void* Renderer::GetViewportTextureId() const
{
    if (!m_impl || !m_impl->offscreenEnabled) { return nullptr; }
    if (m_impl->tonemapImGuiDesc != VK_NULL_HANDLE)
    {
        return static_cast<void*>(m_impl->tonemapImGuiDesc);
    }
    return static_cast<void*>(m_impl->viewportImGuiDesc);
}

void* Renderer::GetViewportTextureId(EditorSelectionDebugView debugView) const
{
    if (!m_impl || !m_impl->offscreenEnabled)
    {
        return nullptr;
    }

    switch (debugView)
    {
        case EditorSelectionDebugView::IdBuffer:
            return static_cast<void*>(m_impl->selectionPickImGuiDesc);
        case EditorSelectionDebugView::Mask:
            return static_cast<void*>(m_impl->selectionMaskImGuiDesc);
        case EditorSelectionDebugView::None:
        default:
            if (m_impl->tonemapImGuiDesc != VK_NULL_HANDLE)
            {
                return static_cast<void*>(m_impl->tonemapImGuiDesc);
            }
            return static_cast<void*>(m_impl->viewportImGuiDesc);
    }
}

void* Renderer::GetViewportTextureId(EditorViewportDebugView debugView) const
{
    if (!m_impl || !m_impl->offscreenEnabled)
    {
        return nullptr;
    }

    switch (debugView)
    {
        case EditorViewportDebugView::SelectionEdge:
            return static_cast<void*>(m_impl->selectionEdgeImGuiDesc);
        case EditorViewportDebugView::SceneColor:
        case EditorViewportDebugView::Wireframe:
        case EditorViewportDebugView::EdgedFaces:
            if (m_impl->tonemapImGuiDesc != VK_NULL_HANDLE)
            {
                return static_cast<void*>(m_impl->tonemapImGuiDesc);
            }
            return static_cast<void*>(m_impl->viewportImGuiDesc);
        case EditorViewportDebugView::HdrScene:
            if (m_impl->postProcessSettings.antiAliasingMode == AntiAliasingMode::FXAA)
            {
                return static_cast<void*>(m_impl->fxaaImGuiDesc);
            }
            if (IsTaaMode(m_impl->postProcessSettings.antiAliasingMode))
            {
                return static_cast<void*>(m_impl->taaImGuiDesc);
            }
            if (IsSmaaMode(m_impl->postProcessSettings.antiAliasingMode))
            {
                return static_cast<void*>(m_impl->smaaImGuiDesc);
            }
            return static_cast<void*>(m_impl->viewportImGuiDesc);
        case EditorViewportDebugView::Depth:
            return static_cast<void*>(m_impl->depthDebugImGuiDesc);
        case EditorViewportDebugView::GBufferAlbedoAo:
            return static_cast<void*>(m_impl->gbufferAlbedoAoImGuiDesc);
        case EditorViewportDebugView::GBufferNormal:
            return static_cast<void*>(m_impl->gbufferNormalImGuiDesc);
        case EditorViewportDebugView::GBufferMetallic:
            return static_cast<void*>(m_impl->gbufferMetallicImGuiDesc);
        case EditorViewportDebugView::GBufferRoughness:
            return static_cast<void*>(m_impl->gbufferRoughnessImGuiDesc);
        case EditorViewportDebugView::GBufferEmissive:
            return static_cast<void*>(m_impl->gbufferEmissiveImGuiDesc);
        case EditorViewportDebugView::SSAORaw:
            return static_cast<void*>(m_impl->ssaoRawImGuiDesc);
        case EditorViewportDebugView::SSAOBlur:
            return static_cast<void*>(m_impl->ssaoBlurImGuiDesc);
        case EditorViewportDebugView::Bloom:
            return static_cast<void*>(m_impl->bloomDebugImGuiDesc);
        case EditorViewportDebugView::BloomTexture:
            return static_cast<void*>(m_impl->bloomColorImGuiDesc);
        default:
            if (m_impl->tonemapImGuiDesc != VK_NULL_HANDLE)
            {
                return static_cast<void*>(m_impl->tonemapImGuiDesc);
            }
            return static_cast<void*>(m_impl->viewportImGuiDesc);
    }
}

bool Renderer::IsViewportDebugViewAvailable(EditorViewportDebugView debugView) const
{
    if (!m_impl || !m_impl->offscreenEnabled)
    {
        return false;
    }

    switch (debugView)
    {
        case EditorViewportDebugView::SceneColor:
        case EditorViewportDebugView::Wireframe:
        case EditorViewportDebugView::EdgedFaces:
            return (m_impl->tonemapImGuiDesc != VK_NULL_HANDLE)
                || (m_impl->viewportImGuiDesc != VK_NULL_HANDLE);
        case EditorViewportDebugView::HdrScene:
            if (m_impl->postProcessSettings.antiAliasingMode == AntiAliasingMode::FXAA)
            {
                return m_impl->fxaaImGuiDesc != VK_NULL_HANDLE;
            }
            if (IsTaaMode(m_impl->postProcessSettings.antiAliasingMode))
            {
                return m_impl->taaImGuiDesc != VK_NULL_HANDLE;
            }
            if (IsSmaaMode(m_impl->postProcessSettings.antiAliasingMode))
            {
                return m_impl->smaaImGuiDesc != VK_NULL_HANDLE;
            }
            return m_impl->viewportImGuiDesc != VK_NULL_HANDLE;
        case EditorViewportDebugView::Depth:
            return m_impl->depthDebugImGuiDesc != VK_NULL_HANDLE;
        case EditorViewportDebugView::GBufferAlbedoAo:
            return m_impl->gbufferAlbedoAoImGuiDesc != VK_NULL_HANDLE;
        case EditorViewportDebugView::GBufferNormal:
            return m_impl->gbufferNormalImGuiDesc != VK_NULL_HANDLE;
        case EditorViewportDebugView::GBufferMetallic:
            return m_impl->gbufferMetallicImGuiDesc != VK_NULL_HANDLE;
        case EditorViewportDebugView::GBufferRoughness:
            return m_impl->gbufferRoughnessImGuiDesc != VK_NULL_HANDLE;
        case EditorViewportDebugView::GBufferEmissive:
            return m_impl->gbufferEmissiveImGuiDesc != VK_NULL_HANDLE;
        case EditorViewportDebugView::SSAORaw:
            return m_impl->ssaoRawImGuiDesc != VK_NULL_HANDLE;
        case EditorViewportDebugView::SSAOBlur:
            return m_impl->ssaoBlurImGuiDesc != VK_NULL_HANDLE;
        case EditorViewportDebugView::Bloom:
            return m_impl->bloomDebugImGuiDesc != VK_NULL_HANDLE;
        case EditorViewportDebugView::BloomTexture:
            return m_impl->bloomColorImGuiDesc != VK_NULL_HANDLE;
        case EditorViewportDebugView::SelectionEdge:
            return m_impl->selectionEdgeImGuiDesc != VK_NULL_HANDLE;
        default:
            return false;
    }
}

u32 Renderer::GetViewportWidth() const
{
    return m_impl ? m_impl->viewportWidth : 0;
}

u32 Renderer::GetViewportHeight() const
{
    return m_impl ? m_impl->viewportHeight : 0;
}

bool Renderer::IsOffscreenViewportEnabled() const
{
    return m_impl && m_impl->offscreenEnabled;
}

bool Renderer::InitializeEditorWireCubeMesh(const EditorWireCubeMeshDesc& mesh)
{
    return InitializeEditorWireMesh(
        EditorWirePrimitive::Cube,
        EditorWireMeshDesc{
            .vertices = mesh.vertices,
            .indices = mesh.indices,
        });
}

bool Renderer::InitializeEditorWireMesh(EditorWirePrimitive primitive, const EditorWireMeshDesc& mesh)
{
    if (m_impl == nullptr || mesh.vertices.IsEmpty() || mesh.indices.IsEmpty())
    {
        return false;
    }

    const u32 primitiveIndex = ToWirePrimitiveIndex(primitive);
    if (primitiveIndex >= kEditorWirePrimitiveCount)
    {
        return false;
    }

    if (m_impl->editorWireReady[primitiveIndex])
    {
        return true;
    }

    auto& device = m_impl->device;
    auto& memory = m_impl->memory;

    vkResetCommandPool(device.Device(), m_impl->uploadCommandPool, 0);

    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool = m_impl->uploadCommandPool;
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = 1;

    VkCommandBuffer uploadCmd = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(device.Device(), &allocInfo, &uploadCmd) != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to allocate editor wire mesh upload command buffer");
        return false;
    }

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(uploadCmd, &beginInfo) != VK_SUCCESS)
    {
        vkFreeCommandBuffers(device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to begin editor wire mesh upload command buffer");
        return false;
    }

    VulkanBuffer uploadedVertexBuffer = memory.CreateBufferWithData(
        mesh.vertices.Data(),
        mesh.vertices.SizeBytes(),
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
        uploadCmd);
    VulkanBuffer uploadedIndexBuffer = memory.CreateBufferWithData(
        mesh.indices.Data(),
        mesh.indices.SizeBytes(),
        VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
        uploadCmd);

    if (vkEndCommandBuffer(uploadCmd) != VK_SUCCESS)
    {
        if (uploadedVertexBuffer.buffer != VK_NULL_HANDLE)
        {
            memory.DestroyBuffer(uploadedVertexBuffer);
            uploadedVertexBuffer = {};
        }
        if (uploadedIndexBuffer.buffer != VK_NULL_HANDLE)
        {
            memory.DestroyBuffer(uploadedIndexBuffer);
            uploadedIndexBuffer = {};
        }
        vkFreeCommandBuffers(device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to end editor wire mesh upload command buffer");
        return false;
    }

    VkSubmitInfo submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &uploadCmd;
    if (vkQueueSubmit(device.GraphicsQueue(), 1, &submitInfo, VK_NULL_HANDLE) != VK_SUCCESS)
    {
        if (uploadedVertexBuffer.buffer != VK_NULL_HANDLE)
        {
            memory.DestroyBuffer(uploadedVertexBuffer);
            uploadedVertexBuffer = {};
        }
        if (uploadedIndexBuffer.buffer != VK_NULL_HANDLE)
        {
            memory.DestroyBuffer(uploadedIndexBuffer);
            uploadedIndexBuffer = {};
        }
        vkFreeCommandBuffers(device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to submit editor wire mesh upload command buffer");
        return false;
    }

    m_impl->WarnQueueWaitIdleDuringFrame("UploadEditorWireMesh");
    vkQueueWaitIdle(device.GraphicsQueue());
    memory.FlushDeferredBufferDestroys();
    vkFreeCommandBuffers(device.Device(), m_impl->uploadCommandPool, 1, &uploadCmd);

    if (uploadedVertexBuffer.buffer == VK_NULL_HANDLE
        || uploadedIndexBuffer.buffer == VK_NULL_HANDLE)
    {
        if (uploadedVertexBuffer.buffer != VK_NULL_HANDLE)
        {
            memory.DestroyBuffer(uploadedVertexBuffer);
            uploadedVertexBuffer = {};
        }
        if (uploadedIndexBuffer.buffer != VK_NULL_HANDLE)
        {
            memory.DestroyBuffer(uploadedIndexBuffer);
            uploadedIndexBuffer = {};
        }
        return false;
    }

    if (m_impl->editorWireVertexBuffers[primitiveIndex].buffer != VK_NULL_HANDLE)
    {
        memory.DestroyBuffer(m_impl->editorWireVertexBuffers[primitiveIndex]);
    }
    if (m_impl->editorWireIndexBuffers[primitiveIndex].buffer != VK_NULL_HANDLE)
    {
        memory.DestroyBuffer(m_impl->editorWireIndexBuffers[primitiveIndex]);
    }

    m_impl->editorWireVertexBuffers[primitiveIndex] = uploadedVertexBuffer;
    m_impl->editorWireIndexBuffers[primitiveIndex] = uploadedIndexBuffer;
    m_impl->editorWireIndexCount[primitiveIndex] = static_cast<u32>(mesh.indices.Size());
    m_impl->editorWireReady[primitiveIndex] = true;
    return true;
}

void Renderer::SubmitEditorBoundsDraw(const EditorBoundsDrawDesc& draw)
{
    SubmitEditorWireDraw(EditorWireDrawDesc{
        .primitive = EditorWirePrimitive::Cube,
        .transform = draw.transform,
        .color = draw.color,
    });
}

void Renderer::SubmitEditorWireDraw(const EditorWireDrawDesc& draw)
{
    if (m_impl == nullptr)
    {
        return;
    }

    const u32 primitiveIndex = ToWirePrimitiveIndex(draw.primitive);
    if (primitiveIndex >= kEditorWirePrimitiveCount || !m_impl->editorWireReady[primitiveIndex])
    {
        return;
    }

    if (m_impl->editorBoundsDrawCount >= kMaxEditorBoundsDraws)
    {
        return;
    }

    auto& queued = m_impl->editorBoundsDrawQueue[m_impl->editorBoundsDrawCount++];
    queued.primitive = draw.primitive;
    queued.transform = draw.transform;
    queued.color = Vec4(draw.color.x, draw.color.y, draw.color.z, 1.0f);
}

void Renderer::SetEditorSelectionRenderConfig(const EditorSelectionRenderConfig& config)
{
    if (m_impl == nullptr)
    {
        return;
    }

    m_impl->editorSelectionConfig = config;
}

void Renderer::RequestViewportSelectionPick(u32 viewportPixelX, u32 viewportPixelY)
{
    if (m_impl == nullptr || !m_impl->offscreenEnabled)
    {
        return;
    }

    m_impl->selectionPickRequestPending = true;
    m_impl->selectionPickRequestX = viewportPixelX;
    m_impl->selectionPickRequestY = viewportPixelY;
}

bool Renderer::ConsumeViewportSelectionPickResult(u32& outSelectionObjectId)
{
    outSelectionObjectId = 0;
    if (m_impl == nullptr || !m_impl->selectionPickResultAvailable)
    {
        return false;
    }

    outSelectionObjectId = m_impl->selectionPickResultObjectId;
    m_impl->selectionPickResultAvailable = false;
    m_impl->selectionPickResultObjectId = 0;
    return true;
}

} // namespace Genesis::Render



