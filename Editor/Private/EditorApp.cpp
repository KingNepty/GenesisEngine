/// @file EditorApp.cpp
/// @brief Main editor application implementation.
/// @details Owns ModuleManager, runs the editor loop with ImGui docking layout,
///          handles play/stop mode via scene snapshot/restore, and draws all
///          editor panels (hierarchy, inspector, viewport, console).

#include <Genesis/Editor/EditorApp.h>
#include <Genesis/Editor/EntityNaming.h>
#include <Genesis/Editor/EditorAssets.h>
#include <Genesis/Editor/FontAwesomeIcons.h>
#include <Genesis/Editor/EditorSelectionSystem.h>
#include <Genesis/Editor/ImGuiPanelHelpers.h>
#include <Genesis/Editor/PanelDrawContext.h>
#include <Genesis/Runtime/ModuleManager.h>
#include <Genesis/Runtime/EngineContext.h>
#include <Genesis/Runtime/EngineConfig.h>
#include <Genesis/Runtime/AssetManager.h>
#include <Genesis/Runtime/RenderPrepSystem.h>
#include <Genesis/Runtime/LuaScriptSystem.h>
#include <Genesis/Runtime/AnimatorEventSystem.h>
#include <Genesis/Runtime/VisualScriptSystem.h>
#include <Genesis/Runtime/Profiling/CPUTimer.h>
#include <Genesis/Runtime/Profiling/ProfilerManager.h>
#include <Genesis/Gameplay/GameplayWorld.h>
#include <Genesis/Gameplay/InputActionMap.h>
#include <Genesis/Gameplay/GameplayComponents.h>
#include <Genesis/Gameplay/AbilitySystem.h>
#include <Genesis/Scene/VisualScriptComponent.h>
#include <Genesis/Physics/PhysicsComponents.h>
#include <Genesis/Physics/PhysicsSystem.h>
#include <Genesis/Physics/CharacterControllerSystem.h>
#include <Genesis/Physics/OrbitCameraSystem.h>
#include <Genesis/Physics/PhysicsNarrowphase.h>
#include <Genesis/Physics/PhysicsQueries.h>
#include <Genesis/Core/Types.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Math/Frustum.h>
#include <Genesis/Core/Log/Log.h>
#include <Genesis/Core/Memory/SystemAllocator.h>
#include <Genesis/Core/Memory/FrameAllocator.h>
#include <Genesis/Platform/Platform.h>
#include <Genesis/Platform/Window.h>
#include <Genesis/Platform/Input.h>
#include <Genesis/Platform/Timer.h>
#include <Genesis/Renderer/Renderer.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/Scene/SkeletalAnimationBinding.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/ECS/CommandBuffer.h>
#include <Genesis/ECS/SystemScheduler.h>
#include <Genesis/JobSystem/JobSystem.h>
#include <Genesis/Asset/AssetDatabase.h>
#include <Genesis/Asset/AssetRegistry.h>
#include <Genesis/Asset/AssetLoader.h>
#include <Genesis/Asset/AssetImporter.h>
#include <Genesis/Asset/GenaReader.h>
#include <Genesis/Asset/RuntimeAssetTags.h>
#include <Genesis/Platform/FileWatcher.h>
#include <Genesis/Platform/FileSystem.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Scene/ActiveComponent.h>
#include <Genesis/Scene/AnimatorSystem.h>
#include <Genesis/Scene/AnimationSystem.h>
#include <Genesis/Scene/MeshComponent.h>
#include <Genesis/Scene/SkeletalAnimationComponent.h>
#include <Genesis/Scene/MaterialComponent.h>
#include <Genesis/Scene/MaterialSource.h>
#include <Genesis/Scene/AnimatorSource.h>
#include <Genesis/Scene/RenderSettingsComponent.h>
#include <Genesis/Scene/PostProcessSettingsComponent.h>
#include <Genesis/Scene/TerrainComponent.h>
#include <Genesis/Scene/TerrainEditing.h>
#include <Genesis/Scene/TerrainHeightmap.h>
#include <Genesis/Scene/TerrainInteraction.h>
#include <Genesis/Scene/TerrainSystem.h>
#include <Genesis/Scene/LodSelection.h>
#include <Genesis/Scene/LightComponent.h>
#include <Genesis/Scene/ParticleSystemComponent.h>
#include <Genesis/Scene/CameraComponent.h>
#include <Genesis/Scene/NameComponent.h>
#include <Genesis/Scene/SceneSerializer.h>
#include <Genesis/Scene/World.h>

#include <imgui.h>
#include <imgui_internal.h>
#include <ImGuizmo.h>

#include <glm/common.hpp>

#include <tracy/Tracy.hpp>

#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <array>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <commdlg.h>
#endif

namespace Genesis::Editor
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Editor;
static constexpr bool kEnableTerrainPaintLayerDebugLogs = true;
static constexpr const char* kSnapshotPath = ".editor_snapshot.gscene";
static constexpr const char* kProjectAssetsFolderName = "ProjectAssets";
static constexpr const char* kImporterRelativePath = "build/bin/Debug/GenesisImporter.exe";
static constexpr const char* kPanelLayoutFileName = ".editor_panels.cfg";
static constexpr const char* kRecentScenesFileName = ".editor_recent_scenes.cfg";
static constexpr const char* kEditorSettingsFileName = ".editor_settings.cfg";
static constexpr const char* kSceneCameraStateFileSuffix = ".editorcam.cfg";
static constexpr usize kMaxRecentScenes = 10;
static constexpr f32 kTerrainHeightEqualityEpsilon = 1e-6f;

[[nodiscard]] static std::vector<Asset::MeshLOD> BuildEffectiveMeshLods(const Asset::AssetDescriptor& descriptor)
{
    if (descriptor.assetType != Asset::GenaAssetType::Mesh)
    {
        return {};
    }

    std::vector<Asset::MeshLOD> lods = descriptor.lods;
    if (lods.empty())
    {
        Asset::MeshLOD lod0{};
        lod0.mesh = descriptor.assetId;
        lods.push_back(lod0);
    }

    if (!lods.empty() && !lods[0].mesh.IsValid())
    {
        lods[0].mesh = descriptor.assetId;
    }

    return lods;
}

template<typename TValue>
void ReserveWithDoubling(std::vector<TValue>& vector, usize requiredCapacity, u32* outReallocCounter)
{
    if (requiredCapacity <= vector.capacity())
    {
        return;
    }

    usize newCapacity = (vector.capacity() > 0u) ? vector.capacity() : 64u;
    while (newCapacity < requiredCapacity)
    {
        newCapacity *= 2u;
    }

    vector.reserve(newCapacity);
    if (outReallocCounter != nullptr)
    {
        *outReallocCounter += 1u;
    }
}

[[nodiscard]] static i32 EncodeFoliageCellCoordByType(i32 coord, bool isGrass)
{
    static constexpr i32 kTreeCellCoordOffset = 1 << 27;
    return isGrass ? coord : (coord + kTreeCellCoordOffset);
}

[[nodiscard]] static f32 MaxFoliageTypeCullDistance(const Scene::TerrainFoliageComponent& foliage,
                                                    Scene::FoliageRenderType renderType,
                                                    bool& outHasUnlimitedRange)
{
    outHasUnlimitedRange = false;
    f32 maxDistance = 0.0f;
    for (const Scene::FoliageType& type : foliage.foliageTypes)
    {
        if (!type.enabled || type.renderType != renderType)
        {
            continue;
        }

        const f32 cullEndDistance = std::max(type.cullEndDistance, 0.0f);
        if (cullEndDistance <= 0.0f)
        {
            outHasUnlimitedRange = true;
            return 0.0f;
        }

        maxDistance = std::max(maxDistance, cullEndDistance);
    }

    return maxDistance;
}

void BuildVisibleFoliageCellKeyListForEditor(const Scene::TerrainComponent& terrain,
                                             const Scene::TransformComponent& terrainTransform,
                                             const Vec3& cameraPosition,
                                             bool hasCameraPosition,
                                             std::vector<Scene::FoliageCellKey>& outCellKeys,
                                             u32& outCellsChecked,
                                             u32* outReallocCounter)
{
    outCellKeys.clear();
    outCellsChecked = 0u;

    const Scene::TerrainFoliageComponent& foliage = terrain.foliage;
    if (foliage.cells.empty())
    {
        return;
    }

    if (!hasCameraPosition)
    {
        return;
    }

    bool grassUnlimited = false;
    bool treeUnlimited = false;
    const f32 grassMaxCullDistance = MaxFoliageTypeCullDistance(foliage, Scene::FoliageRenderType::Grass, grassUnlimited);
    const f32 treeMaxCullDistance = MaxFoliageTypeCullDistance(foliage, Scene::FoliageRenderType::Mesh, treeUnlimited);

    const Mat4x4 inverseWorld = terrainTransform.worldMatrix.Inverse();
    const Vec3 localCamera = inverseWorld.TransformPoint(cameraPosition);
    auto appendCellsForType = [&](f32 maxCullDistance, bool unlimitedRange, f32 cellSize, bool isGrass)
    {
        if (cellSize <= 0.0f)
        {
            return;
        }

        const f32 safeCellSize = std::max(cellSize, 1.0f);
        f32 effectiveCullDistance = std::max(maxCullDistance, 0.0f);
        if (unlimitedRange)
        {
            effectiveCullDistance = std::max(terrain.maxRenderDistance, safeCellSize);
        }
        if (effectiveCullDistance <= 0.0f)
        {
            return;
        }

        const i32 centerX = static_cast<i32>(std::floor(localCamera.x / safeCellSize));
        const i32 centerZ = static_cast<i32>(std::floor(localCamera.z / safeCellSize));
        const i32 radius = std::max(0, static_cast<i32>(std::ceil(effectiveCullDistance / safeCellSize)));
        const usize candidateCount = static_cast<usize>((radius * 2 + 1) * (radius * 2 + 1));
        ReserveWithDoubling(outCellKeys, outCellKeys.size() + candidateCount, outReallocCounter);

        for (i32 z = centerZ - radius; z <= centerZ + radius; ++z)
        {
            for (i32 x = centerX - radius; x <= centerX + radius; ++x)
            {
                ++outCellsChecked;
                outCellKeys.push_back(Scene::FoliageCellKey{
                    EncodeFoliageCellCoordByType(x, isGrass),
                    0,
                    EncodeFoliageCellCoordByType(z, isGrass) });
            }
        }
    };

    appendCellsForType(grassMaxCullDistance, grassUnlimited, foliage.grassCellSize, true);
    appendCellsForType(treeMaxCullDistance, treeUnlimited, foliage.treeCellSize, false);
}

[[nodiscard]] static Vec4 GetTerrainLayerDebugColor(u32 layerIndex)
{
    switch (layerIndex)
    {
        case 0u: return Vec4(1.0f, 0.1f, 0.1f, 1.0f);
        case 1u: return Vec4(0.1f, 1.0f, 0.1f, 1.0f);
        case 2u: return Vec4(0.1f, 0.3f, 1.0f, 1.0f);
        case 3u: return Vec4(1.0f, 0.9f, 0.1f, 1.0f);
        default: return Vec4(1.0f, 0.0f, 1.0f, 1.0f);
    }
}

[[nodiscard]] static Vec3 GetTerrainLodDebugColor(u32 lodLevel)
{
    switch (lodLevel)
    {
        case 0u: return Vec3(0.10f, 0.92f, 0.34f);
        case 1u: return Vec3(0.16f, 0.74f, 0.96f);
        case 2u: return Vec3(0.98f, 0.72f, 0.20f);
        default: return Vec3(0.95f, 0.30f, 0.28f);
    }
}

static constexpr const char* kHierarchyWindowName    = "Hierarchy";
static constexpr const char* kInspectorWindowName    = "Inspector";
static constexpr const char* kViewportWindowName     = "Viewport";
static constexpr const char* kConsoleWindowName      = "Console";
static constexpr const char* kAssetBrowserWindowName = "Asset Browser";
static constexpr const char* kMaterialEditorWindowName = "Material Editor";
static constexpr const char* kAnimationSystemWindowName = "Animation System";
static constexpr const char* kTerrainWindowName = "Terrain";
static constexpr const char* kFoliageWindowName = "Foliage";
static constexpr const char* kRenderSettingsWindowName = "Render Settings";
static constexpr const char* kPostProcessSettingsWindowName = "Post Process Settings";
static constexpr const char* kImportSettingsWindowName = "Import Settings";
static constexpr const char* kProfilerWindowName = "Profiler";

[[nodiscard]] static bool TerrainHeightsDiffer(f32 lhs, f32 rhs)
{
    return std::fabs(lhs - rhs) > kTerrainHeightEqualityEpsilon;
}

[[nodiscard]] static bool TerrainPaintWeightsDiffer(const glm::vec4& lhs, const glm::vec4& rhs)
{
    return std::fabs(lhs.x - rhs.x) > kTerrainHeightEqualityEpsilon
        || std::fabs(lhs.y - rhs.y) > kTerrainHeightEqualityEpsilon
        || std::fabs(lhs.z - rhs.z) > kTerrainHeightEqualityEpsilon
        || std::fabs(lhs.w - rhs.w) > kTerrainHeightEqualityEpsilon;
}

[[nodiscard]] static bool FoliageFloatNear(f32 lhs, f32 rhs, f32 epsilon = 1e-4f)
{
    return std::fabs(lhs - rhs) <= epsilon;
}

[[nodiscard]] static bool FoliageVec3Near(const glm::vec3& lhs, const glm::vec3& rhs)
{
    return FoliageFloatNear(lhs.x, rhs.x)
        && FoliageFloatNear(lhs.y, rhs.y)
        && FoliageFloatNear(lhs.z, rhs.z);
}

[[nodiscard]] static bool FoliageQuatNear(const glm::quat& lhs, const glm::quat& rhs)
{
    return FoliageFloatNear(lhs.x, rhs.x)
        && FoliageFloatNear(lhs.y, rhs.y)
        && FoliageFloatNear(lhs.z, rhs.z)
        && FoliageFloatNear(lhs.w, rhs.w);
}

[[nodiscard]] static bool FoliageIdentityMatches(const Scene::FoliageInstance& lhs,
                                                 const Scene::FoliageInstance& rhs)
{
    if (lhs.id != 0 && rhs.id != 0)
    {
        return lhs.id == rhs.id;
    }

    return lhs.foliageTypeIndex == rhs.foliageTypeIndex
        && FoliageVec3Near(lhs.position, rhs.position)
        && FoliageQuatNear(lhs.rotation, rhs.rotation)
        && FoliageVec3Near(lhs.scale, rhs.scale)
        && lhs.sourceSurface == rhs.sourceSurface
        && lhs.sourceSurfaceType == rhs.sourceSurfaceType;
}

static constexpr const char* kTerrainTypeLabels[] =
{
    "Static",
    "Infinite",
    "Voxel",
    "Voxel (Infinite)",
};

static constexpr const char* kTerrainTypeDescriptions[] =
{
    "Fixed terrain mesh stored entirely in memory.",
    "Streamed terrain chunks around the camera.",
    "Editable volumetric terrain.",
    "Streamed editable voxel world.",
};

static bool s_showPreferences = false;

[[nodiscard]] const char* GetTerrainTypeLabel(Scene::TerrainType type)
{
    const u32 typeIndex = static_cast<u32>(type);
    if (typeIndex >= static_cast<u32>(sizeof(kTerrainTypeLabels) / sizeof(kTerrainTypeLabels[0])))
    {
        return kTerrainTypeLabels[0];
    }

    return kTerrainTypeLabels[typeIndex];
}

[[nodiscard]] const char* GetTerrainTypeDescription(Scene::TerrainType type)
{
    const u32 typeIndex = static_cast<u32>(type);
    if (typeIndex >= static_cast<u32>(sizeof(kTerrainTypeDescriptions) / sizeof(kTerrainTypeDescriptions[0])))
    {
        return kTerrainTypeDescriptions[0];
    }

    return kTerrainTypeDescriptions[typeIndex];
}

[[nodiscard]] const char* GetTerrainBuildToolLabel(TerrainBuildTool tool)
{
    switch (tool)
    {
        case TerrainBuildTool::Sculpt:  return "Sculpt";
        case TerrainBuildTool::Smooth:  return "Smooth";
        case TerrainBuildTool::Flatten: return "Flatten";
        case TerrainBuildTool::Noise:   return "Noise";
        default:                        return "Sculpt";
    }
}

[[nodiscard]] const char* GetTerrainBrushShapeLabel(TerrainBrushShape shape)
{
    switch (shape)
    {
        case TerrainBrushShape::Circle:       return "Circle";
        case TerrainBrushShape::Square:       return "Square";
        case TerrainBrushShape::AlphaTexture: return "Alpha Texture";
        default:                              return "Circle";
    }
}

[[nodiscard]] const char* GetTerrainBrushFalloffLabel(TerrainBrushFalloff falloff)
{
    switch (falloff)
    {
        case TerrainBrushFalloff::Smooth:   return "Smooth";
        case TerrainBrushFalloff::Linear:   return "Linear";
        case TerrainBrushFalloff::Constant: return "Constant";
        default:                            return "Smooth";
    }
}

[[nodiscard]] const char* GetTerrainSculptDirectionLabel(TerrainSculptDirection direction)
{
    switch (direction)
    {
        case TerrainSculptDirection::Raise: return "Raise";
        case TerrainSculptDirection::Lower: return "Lower";
        default:                            return "Raise";
    }
}

[[nodiscard]] const char* GetTerrainFlattenModeLabel(TerrainFlattenMode mode)
{
    switch (mode)
    {
        case TerrainFlattenMode::Both:      return "Both";
        case TerrainFlattenMode::RaiseOnly: return "Raise Only";
        case TerrainFlattenMode::LowerOnly: return "Lower Only";
        default:                            return "Both";
    }
}

[[nodiscard]] const char* GetTerrainFlattenTargetModeLabel(TerrainFlattenTargetMode mode)
{
    switch (mode)
    {
        case TerrainFlattenTargetMode::BrushSample:  return "Auto Flat";
        case TerrainFlattenTargetMode::TargetHeight: return "Target Height";
        default:                                     return "Auto Flat";
    }
}

[[nodiscard]] const char* GetTerrainNoiseModeLabel(TerrainNoiseMode mode)
{
    switch (mode)
    {
        case TerrainNoiseMode::Both:      return "Both";
        case TerrainNoiseMode::RaiseOnly: return "Raise Only";
        case TerrainNoiseMode::LowerOnly: return "Lower Only";
        default:                          return "Both";
    }
}

[[nodiscard]] const char* GetTerrainBaseHeightModeLabel(Scene::TerrainBaseHeightMode mode)
{
    switch (mode)
    {
        case Scene::TerrainBaseHeightMode::Flat:  return "Flat";
        case Scene::TerrainBaseHeightMode::Noise: return "Noise";
        default:                                  return "Flat";
    }
}

[[nodiscard]] const char* GetTerrainAutoPaintModeLabel(Scene::TerrainAutoPaintMode mode)
{
    switch (mode)
    {
        case Scene::TerrainAutoPaintMode::AutomaticOnly:          return "Automatic Only";
        case Scene::TerrainAutoPaintMode::AutoPlusPaint:          return "Auto Plus Paint";
        case Scene::TerrainAutoPaintMode::PaintOverridesAuto:     return "Paint Overrides Auto";
        case Scene::TerrainAutoPaintMode::AutoWithPaintExclusion: return "Auto With Paint Exclusion";
        default:                                                  return "Paint Overrides Auto";
    }
}

[[nodiscard]] const char* GetNoiseTypeLabel(Scene::NoiseType type)
{
    switch (type)
    {
        case Scene::NoiseType::Perlin:  return "Perlin";
        case Scene::NoiseType::Simplex: return "Simplex";
        case Scene::NoiseType::Value:   return "Value";
        default:                        return "Perlin";
    }
}

[[nodiscard]] bool DrawTerrainNoiseSettingsControls(Scene::TerrainNoiseSettings& noise, const char* id)
{
    ImGui::PushID(id);
    bool changed = false;

    if (BeginPropertyGrid("NoiseGrid"))
    {
        DrawPropertyRowLabel("Noise Type");
        if (ImGui::BeginCombo("##NoiseType", GetNoiseTypeLabel(noise.type)))
        {
            for (u32 i = 0; i < 3u; ++i)
            {
                const Scene::NoiseType type = static_cast<Scene::NoiseType>(i);
                const bool selected = (noise.type == type);
                if (ImGui::Selectable(GetNoiseTypeLabel(type), selected))
                {
                    noise.type = type;
                    changed = true;
                }
                if (selected)
                {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }

        int seed = static_cast<int>(noise.seed);
        if (DrawPropertyDragInt("Seed", &seed, 1.0f, 0, INT_MAX))
        {
            noise.seed = static_cast<u32>(seed);
            changed = true;
        }

        if (DrawPropertyDragFloat("Frequency", &noise.frequency, 0.001f, 0.000001f, 1000.0f, "%.6f"))
        {
            noise.frequency = std::max(noise.frequency, 0.000001f);
            changed = true;
        }

        int octaves = static_cast<int>(noise.octaves);
        if (DrawPropertyDragInt("Octaves", &octaves, 1.0f, 1, 64))
        {
            noise.octaves = static_cast<u32>(octaves);
            changed = true;
        }

        if (DrawPropertyDragFloat("Lacunarity", &noise.lacunarity, 0.01f, 0.000001f, 16.0f, "%.3f"))
        {
            noise.lacunarity = std::max(noise.lacunarity, 0.000001f);
            changed = true;
        }
        if (DrawPropertyDragFloat("Persistence", &noise.persistence, 0.01f, 0.0f, 1.0f, "%.3f"))
        {
            noise.persistence = std::max(noise.persistence, 0.0f);
            changed = true;
        }
        if (DrawPropertyDragFloat("Height Scale", &noise.heightScale, 0.01f, 0.0f, 1000.0f, "%.3f"))
        {
            noise.heightScale = std::max(noise.heightScale, 0.0f);
            changed = true;
        }
        if (DrawPropertyDragFloat("Height Offset", &noise.heightOffset, 0.01f, -1000.0f, 1000.0f, "%.3f"))
        {
            changed = true;
        }
        if (DrawPropertyCheckbox("Normalize", &noise.normalize))
        {
            changed = true;
        }
        EndPropertyGrid();
    }

    ImGui::PopID();
    return changed;
}

[[nodiscard]] static Scene::TerrainBuildTool ToSceneTerrainBuildTool(TerrainBuildTool tool)
{
    switch (tool)
    {
        case TerrainBuildTool::Sculpt:  return Scene::TerrainBuildTool::Sculpt;
        case TerrainBuildTool::Smooth:  return Scene::TerrainBuildTool::Smooth;
        case TerrainBuildTool::Flatten: return Scene::TerrainBuildTool::Flatten;
        case TerrainBuildTool::Noise:   return Scene::TerrainBuildTool::Noise;
        default:                        return Scene::TerrainBuildTool::Sculpt;
    }
}

[[nodiscard]] static Scene::BrushShape ToSceneBrushShape(TerrainBrushShape shape)
{
    switch (shape)
    {
        case TerrainBrushShape::Circle:       return Scene::BrushShape::Circle;
        case TerrainBrushShape::Square:       return Scene::BrushShape::Square;
        case TerrainBrushShape::AlphaTexture: return Scene::BrushShape::AlphaTexture;
        default:                              return Scene::BrushShape::Circle;
    }
}

[[nodiscard]] static Scene::BrushFalloff ToSceneBrushFalloff(TerrainBrushFalloff falloff)
{
    switch (falloff)
    {
        case TerrainBrushFalloff::Smooth:   return Scene::BrushFalloff::Smooth;
        case TerrainBrushFalloff::Linear:   return Scene::BrushFalloff::Linear;
        case TerrainBrushFalloff::Constant: return Scene::BrushFalloff::Constant;
        default:                            return Scene::BrushFalloff::Smooth;
    }
}

[[nodiscard]] static Scene::TerrainFlattenMode ToSceneFlattenMode(TerrainFlattenMode mode)
{
    switch (mode)
    {
        case TerrainFlattenMode::Both:      return Scene::TerrainFlattenMode::Both;
        case TerrainFlattenMode::RaiseOnly: return Scene::TerrainFlattenMode::RaiseOnly;
        case TerrainFlattenMode::LowerOnly: return Scene::TerrainFlattenMode::LowerOnly;
        default:                            return Scene::TerrainFlattenMode::Both;
    }
}

[[nodiscard]] static Scene::TerrainNoiseMode ToSceneNoiseMode(TerrainNoiseMode mode)
{
    switch (mode)
    {
        case TerrainNoiseMode::Both:      return Scene::TerrainNoiseMode::Both;
        case TerrainNoiseMode::RaiseOnly: return Scene::TerrainNoiseMode::RaiseOnly;
        case TerrainNoiseMode::LowerOnly: return Scene::TerrainNoiseMode::LowerOnly;
        default:                          return Scene::TerrainNoiseMode::Both;
    }
}

[[nodiscard]] static f32 ComputeTerrainBrushLocalRadius(const Mat4x4& terrainWorldMatrix, f32 worldRadius)
{
    const Vec3 worldScale = terrainWorldMatrix.GetScale();
    const f32 safeScaleX = std::max(std::fabs(worldScale.x), 0.001f);
    const f32 safeScaleZ = std::max(std::fabs(worldScale.z), 0.001f);
    const f32 averageHorizontalScale = std::max((safeScaleX + safeScaleZ) * 0.5f, 0.001f);
    return std::max(worldRadius, 0.1f) / averageHorizontalScale;
}

[[nodiscard]] static bool TerrainBrushCanModifySamples(TerrainBuildTool tool,
                                                       f32 brushStrength,
                                                       f32 noiseStrength,
                                                       f32 deltaTime)
{
    const f32 safeStrength = std::max(brushStrength, 0.0f);
    if (safeStrength <= 0.0f)
    {
        return false;
    }

    switch (tool)
    {
        case TerrainBuildTool::Sculpt:
            return deltaTime > 0.0f;
        case TerrainBuildTool::Smooth:
        case TerrainBuildTool::Flatten:
            return true;
        case TerrainBuildTool::Noise:
            return noiseStrength > 0.0f;
        default:
            return false;
    }
}

[[nodiscard]] static bool TerrainPaintCanModifySplat(const Scene::TerrainComponent& terrain,
                                                     f32 brushStrength)
{
    const f32 safeStrength = std::clamp(brushStrength, 0.0f, 1.0f);
    if (safeStrength <= 0.0f
        || terrain.splatMapResolution == 0u
        || terrain.selectedPaintLayer < 0
        || static_cast<u32>(terrain.selectedPaintLayer) >= Scene::kMaxTerrainPaintLayers)
    {
        return false;
    }

    const u32 selectedLayer = static_cast<u32>(terrain.selectedPaintLayer);
    if (!terrain.paintLayerUsed[selectedLayer])
    {
        return false;
    }

    const Scene::TerrainMaterialLayer& layer = terrain.paintLayers[selectedLayer];
    return layer.visible && !layer.locked;
}

[[nodiscard]] static bool FoliageBrushCanModifyInstances(const Scene::TerrainComponent& terrain,
                                                         Scene::FoliagePlacementMode mode,
                                                         f32 brushSize,
                                                         f32 brushStrength,
                                                         f32 brushDensity,
                                                         int selectedFoliageType,
                                                         f32 deltaTime)
{
    if (terrain.foliage.foliageTypes.empty())
    {
        return false;
    }

    if (mode == Scene::FoliagePlacementMode::Erase)
    {
        return brushSize > 0.0f;
    }

    if (selectedFoliageType < 0
        || static_cast<usize>(selectedFoliageType) >= terrain.foliage.foliageTypes.size())
    {
        return false;
    }

    const Scene::FoliageType& type = terrain.foliage.foliageTypes[static_cast<usize>(selectedFoliageType)];
    if (!type.paintOnTerrain && !type.paintOnStaticMeshes)
    {
        return false;
    }

    if (mode == Scene::FoliagePlacementMode::Single)
    {
        return true;
    }

    const f32 effectiveDensity = Scene::IsProceduralGrassRenderType(type.renderType)
        ? std::max(brushDensity, 0.0f)
        : (std::max(brushDensity, 0.0f) * std::max(type.density, 0.0f));

    return brushSize > 0.0f
        && effectiveDensity > 0.0f
        && brushStrength > 0.0f
        && deltaTime > 0.0f;
}

[[nodiscard]] static bool ApproximatelyEqualFloat(f32 a, f32 b, f32 epsilon = 0.01f)
{
    return std::fabs(a - b) <= epsilon;
}

[[nodiscard]] static f32 SignOrOne(f32 value)
{
    return (value < 0.0f) ? -1.0f : 1.0f;
}

[[nodiscard]] static bool IsTerrainPatchEntity(const ECS::Registry& registry, ECS::Entity entity)
{
    if (!entity.IsValid() || !registry.IsAlive(entity))
    {
        return false;
    }

    const Scene::MeshComponent* mesh = registry.TryGetComponent<Scene::MeshComponent>(entity);
    return mesh != nullptr && mesh->geometryType == Scene::MeshGeometryType::TerrainPatch;
}

static Scene::TerrainComponent* TryGetOrRecoverTerrainComponent(ECS::Registry& registry, ECS::Entity entity);

[[nodiscard]] static bool IsFoliageOwnerEntity(const ECS::Registry& registry, ECS::Entity entity)
{
    if (!entity.IsValid() || !registry.IsAlive(entity))
    {
        return false;
    }

    if (registry.HasComponent<Scene::TerrainComponent>(entity))
    {
        return true;
    }

    return registry.HasComponent<Scene::MeshComponent>(entity)
        && registry.HasComponent<Scene::TransformComponent>(entity);
}

[[nodiscard]] static Scene::TerrainComponent* TryGetOrCreateFoliageOwnerComponent(ECS::Registry& registry,
                                                                                   ECS::Entity entity,
                                                                                   bool& outCreated)
{
    outCreated = false;

    if (!entity.IsValid() || !registry.IsAlive(entity))
    {
        return nullptr;
    }

    if (Scene::TerrainComponent* terrain = registry.TryGetComponent<Scene::TerrainComponent>(entity))
    {
        return terrain;
    }

    if (IsTerrainPatchEntity(registry, entity))
    {
        return TryGetOrRecoverTerrainComponent(registry, entity);
    }

    if (!registry.HasComponent<Scene::MeshComponent>(entity)
        || !registry.HasComponent<Scene::TransformComponent>(entity))
    {
        return nullptr;
    }

    Scene::TerrainComponent foliageOwner{};
    foliageOwner.type = Scene::TerrainType::Static;
    foliageOwner.autoRebuild = false;
    foliageOwner.enableLOD = false;
    foliageOwner.useLODSkirts = false;
    foliageOwner.Initialize(2u);
    foliageOwner.SetDimensions(1.0f, 1.0f, 1.0f);
    foliageOwner.foliage.dirty = true;
    foliageOwner.foliage.dirtyAllBatches = true;
    foliageOwner.foliage.cellsDirty = true;
    registry.AddComponent<Scene::TerrainComponent>(entity, foliageOwner);
    outCreated = true;
    return registry.TryGetComponent<Scene::TerrainComponent>(entity);
}

[[nodiscard]] static Scene::TerrainComponent* TryGetFoliageOwnerComponent(ECS::Registry& registry,
                                                                          ECS::Entity entity)
{
    if (!entity.IsValid() || !registry.IsAlive(entity))
    {
        return nullptr;
    }

    if (Scene::TerrainComponent* terrain = registry.TryGetComponent<Scene::TerrainComponent>(entity))
    {
        return terrain;
    }

    if (IsTerrainPatchEntity(registry, entity))
    {
        return TryGetOrRecoverTerrainComponent(registry, entity);
    }

    return nullptr;
}

[[nodiscard]] static bool NormalizeTerrainFootprintScale(Scene::TransformComponent& transform,
                                                         const Scene::TerrainComponent& terrain)
{
    const f32 absScaleX = std::fabs(transform.localScale.x);
    const f32 absScaleZ = std::fabs(transform.localScale.z);
    const bool duplicatesFootprint =
        ApproximatelyEqualFloat(absScaleX, terrain.width)
        && ApproximatelyEqualFloat(absScaleZ, terrain.length);
    if (!duplicatesFootprint)
    {
        return false;
    }

    transform.localScale.x = SignOrOne(transform.localScale.x);
    transform.localScale.z = SignOrOne(transform.localScale.z);
    transform.dirty = true;
    return true;
}

static Scene::TerrainComponent* TryGetOrRecoverTerrainComponent(ECS::Registry& registry, ECS::Entity entity)
{
    if (!entity.IsValid() || !registry.IsAlive(entity))
    {
        return nullptr;
    }

    if (Scene::TerrainComponent* terrain = registry.TryGetComponent<Scene::TerrainComponent>(entity))
    {
        return terrain;
    }

    Scene::MeshComponent* mesh = registry.TryGetComponent<Scene::MeshComponent>(entity);
    if (mesh == nullptr || mesh->geometryType != Scene::MeshGeometryType::TerrainPatch)
    {
        return nullptr;
    }

    Scene::TerrainComponent terrain{};
    terrain.type = Scene::TerrainType::Static;
    terrain.chunkResolution = 129u;
    terrain.Initialize(512u);
    terrain.lodDistances = { 0.0f, 80.0f, 180.0f, 350.0f };
    terrain.lodDistance = terrain.lodDistances[1];
    terrain.maxRenderDistance = 1500.0f;

    f32 recoveredWidth = 1000.0f;
    f32 recoveredLength = 1000.0f;
    bool normalizeTransformScale = false;

    if (const Physics::ColliderComponent* collider = registry.TryGetComponent<Physics::ColliderComponent>(entity))
    {
        if (collider->type == Physics::ColliderType::Plane
            && (std::fabs(collider->planeExtents.x - 0.5f) > 0.0001f
                || std::fabs(collider->planeExtents.z - 0.5f) > 0.0001f))
        {
            recoveredWidth = std::max(std::fabs(collider->planeExtents.x) * 2.0f, 1.0f);
            recoveredLength = std::max(std::fabs(collider->planeExtents.z) * 2.0f, 1.0f);
        }
        else if (const Scene::TransformComponent* transform = registry.TryGetComponent<Scene::TransformComponent>(entity))
        {
            recoveredWidth = std::max(std::fabs(transform->localScale.x), 1.0f);
            recoveredLength = std::max(std::fabs(transform->localScale.z), 1.0f);
            normalizeTransformScale = true;
        }
    }
    else if (const Scene::TransformComponent* transform = registry.TryGetComponent<Scene::TransformComponent>(entity))
    {
        recoveredWidth = std::max(std::fabs(transform->localScale.x), 1.0f);
        recoveredLength = std::max(std::fabs(transform->localScale.z), 1.0f);
        normalizeTransformScale = true;
    }

    terrain.SetDimensions(recoveredWidth, recoveredLength, 100.0f);
    terrain.material = mesh->materialAssetId;
    terrain.castShadows = mesh->castShadows;
    terrain.receiveShadows = true;

    registry.AddComponent<Scene::TerrainComponent>(entity, terrain);
    Scene::TerrainComponent* recovered = registry.TryGetComponent<Scene::TerrainComponent>(entity);
    if (recovered == nullptr)
    {
        return nullptr;
    }

    if (normalizeTransformScale)
    {
        if (Scene::TransformComponent* transform = registry.TryGetComponent<Scene::TransformComponent>(entity))
        {
            static_cast<void>(NormalizeTerrainFootprintScale(*transform, *recovered));
        }
    }

    return recovered;
}

[[nodiscard]] static ECS::Entity ResolveFoliageTerrainEntity(ECS::Registry& registry,
                                                            ECS::Entity selectedEntity,
                                                            ECS::Entity lastTerrainEntity)
{
    const auto isFoliageCandidate = [&](ECS::Entity entity) -> bool
    {
        return IsFoliageOwnerEntity(registry, entity);
    };

    if (isFoliageCandidate(selectedEntity))
    {
        return selectedEntity;
    }

    if (isFoliageCandidate(lastTerrainEntity))
    {
        return lastTerrainEntity;
    }

    ECS::Entity firstTerrainEntity = ECS::Entity::Invalid();
    ECS::Query<ECS::Read<Scene::TerrainComponent>, ECS::Read<Scene::TransformComponent>> terrainQuery(registry);
    terrainQuery.ForEachWithEntity(
        [&](ECS::Entity entity, const Scene::TerrainComponent&, const Scene::TransformComponent&)
        {
            if (!firstTerrainEntity.IsValid())
            {
                firstTerrainEntity = entity;
            }
        });
    if (firstTerrainEntity.IsValid())
    {
        return firstTerrainEntity;
    }

    ECS::Entity firstTerrainPatchEntity = ECS::Entity::Invalid();
    ECS::Query<ECS::Read<Scene::MeshComponent>, ECS::Read<Scene::TransformComponent>> terrainPatchQuery(registry);
    terrainPatchQuery.ForEachWithEntity(
        [&](ECS::Entity entity, const Scene::MeshComponent& mesh, const Scene::TransformComponent&)
        {
            if (firstTerrainPatchEntity.IsValid() || mesh.geometryType != Scene::MeshGeometryType::TerrainPatch)
            {
                return;
            }

            firstTerrainPatchEntity = entity;
        });

    return firstTerrainPatchEntity;
}

[[nodiscard]] static bool BuildViewportPickRay(const EditorState& state,
                                              const Platform::Input& input,
                                              const Scene::Camera& camera,
                                              u32 renderWidth,
                                              u32 renderHeight,
                                              Ray& outRay)
{
    if (renderWidth == 0u
        || renderHeight == 0u
        || state.viewportWidth <= 0.0f
        || state.viewportHeight <= 0.0f)
    {
        return false;
    }

    const f32 mouseX = static_cast<f32>(input.MouseX());
    const f32 mouseY = static_cast<f32>(input.MouseY());
    const f32 viewportMaxX = state.viewportScreenX + state.viewportWidth;
    const f32 viewportMaxY = state.viewportScreenY + state.viewportHeight;
    if (mouseX < state.viewportScreenX || mouseX > viewportMaxX || mouseY < state.viewportScreenY || mouseY > viewportMaxY)
    {
        return false;
    }

    const f32 localViewportX = mouseX - state.viewportScreenX;
    const f32 localViewportY = mouseY - state.viewportScreenY;
    const f32 uvSpanX = state.viewportUvMaxX - state.viewportUvMinX;
    const f32 uvSpanY = state.viewportUvMaxY - state.viewportUvMinY;
    if (uvSpanX <= kEpsilon || uvSpanY <= kEpsilon)
    {
        return false;
    }

    const f32 normalizedX = std::clamp(localViewportX / state.viewportWidth, 0.0f, 1.0f);
    const f32 normalizedY = std::clamp(localViewportY / state.viewportHeight, 0.0f, 1.0f);
    const f32 renderMouseX = (state.viewportUvMinX + normalizedX * uvSpanX) * static_cast<f32>(renderWidth);
    const f32 renderMouseY = (state.viewportUvMinY + normalizedY * uvSpanY) * static_cast<f32>(renderHeight);

    const f32 ndcX = (renderMouseX / static_cast<f32>(renderWidth)) * 2.0f - 1.0f;
    const f32 ndcY = 1.0f - (renderMouseY / static_cast<f32>(renderHeight)) * 2.0f;
    const f32 tanHalfFov = std::tan(camera.fovY * 0.5f);
    const Vec3 direction = Vec3(
        camera.Right() * (ndcX * camera.aspectRatio * tanHalfFov)
        + camera.Up() * (ndcY * tanHalfFov)
        + camera.Forward()).NormalizedSafe();
    if (direction.LengthSquared() <= kEpsilon * kEpsilon)
    {
        return false;
    }

    outRay = Ray(camera.position, direction);
    return true;
}

[[nodiscard]] static Quat BuildRotationFromUpToNormal(Vec3 normal)
{
    const Vec3 target = normal.NormalizedSafe();
    if (target.LengthSquared() <= kEpsilon * kEpsilon)
    {
        return Quat::Identity();
    }

    const Vec3 from = Vec3::Up();
    const f32 dot = std::clamp(from.Dot(target), -1.0f, 1.0f);
    if (dot >= 1.0f - 1e-5f)
    {
        return Quat::Identity();
    }

    if (dot <= -1.0f + 1e-5f)
    {
        return Quat::FromAxisAngle(Vec3::Right(), kPi);
    }

    const Vec3 axis = from.Cross(target).NormalizedSafe();
    if (axis.LengthSquared() <= kEpsilon * kEpsilon)
    {
        return Quat::Identity();
    }

    return Quat::FromAxisAngle(axis, std::acos(dot)).Normalized();
}

[[nodiscard]] bool ContainsIgnoreCaseAscii(const char* text, const char* filter)
{
    if (text == nullptr || filter == nullptr)
    {
        return false;
    }

    if (filter[0] == '\0')
    {
        return true;
    }

    const usize filterLength = std::strlen(filter);
    for (usize i = 0; text[i] != '\0'; ++i)
    {
        usize matched = 0;
        while (matched < filterLength)
        {
            const char textChar = text[i + matched];
            if (textChar == '\0')
            {
                return false;
            }

            if (static_cast<char>(std::tolower(static_cast<unsigned char>(textChar)))
                != static_cast<char>(std::tolower(static_cast<unsigned char>(filter[matched]))))
            {
                break;
            }
            ++matched;
        }

        if (matched == filterLength)
        {
            return true;
        }
    }

    return false;
}

[[nodiscard]] bool IsSupportedHeightmapExtension(const std::string& path)
{
    if (path.empty())
    {
        return false;
    }

    std::string extension = std::filesystem::path(path).extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return extension == ".png"
        || extension == ".jpg"
        || extension == ".jpeg"
        || extension == ".bmp"
        || extension == ".tga";
}

[[nodiscard]] const char* GetTerrainAssetTypeLabel(Asset::GenaAssetType assetType)
{
    switch (assetType)
    {
        case Asset::GenaAssetType::Mesh: return "Mesh";
        case Asset::GenaAssetType::Material: return "Material";
        case Asset::GenaAssetType::Shader: return "Shader";
        case Asset::GenaAssetType::Texture: return "Texture";
        default: return "Asset";
    }
}

[[nodiscard]] bool DrawTerrainAssetPicker(const char* label,
                                          const char* popupId,
                                          const Asset::AssetDatabase* assetDatabase,
                                          Asset::GenaAssetType assetType,
                                          Asset::AssetID& ioSelectedAssetId)
{
    ImGui::PushID(popupId);

    const Asset::AssetDescriptor* selectedDescriptor =
        (assetDatabase != nullptr && ioSelectedAssetId.IsValid())
            ? assetDatabase->FindByID(ioSelectedAssetId)
            : nullptr;

    ImGui::Text("%s", label);
    if (selectedDescriptor != nullptr && selectedDescriptor->assetType == assetType)
    {
        ImGui::TextWrapped("%s", selectedDescriptor->sourcePath);
    }
    else
    {
        ImGui::TextDisabled("None");
    }

    const f32 width = ImGui::GetContentRegionAvail().x;
    const f32 spacing = ImGui::GetStyle().ItemSpacing.x;
    const float browseWidth = (width - spacing) * 0.65f;
    const float clearWidth = width - browseWidth - spacing;

    bool changed = false;
    char browseLabel[96] = {};
    std::snprintf(browseLabel, sizeof(browseLabel), "Browse %s...", GetTerrainAssetTypeLabel(assetType));
    if (ImGui::Button(browseLabel, ImVec2(browseWidth, 0.0f)))
    {
        ImGui::OpenPopup(popupId);
    }
    ImGui::SameLine();
    if (ImGui::Button("Clear", ImVec2(clearWidth, 0.0f)))
    {
        if (ioSelectedAssetId.IsValid())
        {
            ioSelectedAssetId = Asset::AssetID::Invalid();
            changed = true;
        }
    }

    if (ImGui::BeginPopupModal(popupId, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        static char assetFilter[128] = {};
        char hint[96] = {};
        std::snprintf(hint, sizeof(hint), "Filter %s assets...", GetTerrainAssetTypeLabel(assetType));
        ImGui::InputTextWithHint("##TerrainAssetFilter", hint, assetFilter, sizeof(assetFilter));
        ImGui::Separator();

        const Asset::AssetDescriptor* descriptors[2048] = {};
        u32 descriptorCount = 0;
        if (assetDatabase != nullptr)
        {
            descriptorCount = assetDatabase->GetDescriptorsInDirectory(StringView("ProjectAssets"), descriptors, 2048);
        }

        ImGui::BeginChild("TerrainMaterialAssetList", ImVec2(520.0f, 300.0f), true);
        for (u32 i = 0; i < descriptorCount; ++i)
        {
            const Asset::AssetDescriptor* descriptor = descriptors[i];
            if (descriptor == nullptr || descriptor->assetType != assetType)
            {
                continue;
            }

            if (assetFilter[0] != '\0' && !ContainsIgnoreCaseAscii(descriptor->sourcePath, assetFilter))
            {
                continue;
            }

            if (ImGui::Selectable(descriptor->sourcePath, descriptor->assetId == ioSelectedAssetId))
            {
                ioSelectedAssetId = descriptor->assetId;
                changed = true;
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndChild();

        if (ImGui::Button("Close"))
        {
            ImGui::CloseCurrentPopup();
        }

        ImGui::EndPopup();
    }

    ImGui::PopID();
    return changed;
}

[[nodiscard]] bool DrawTerrainMaterialAssetPicker(const Asset::AssetDatabase* assetDatabase,
                                                  Asset::AssetID& ioSelectedAssetId)
{
    return DrawTerrainAssetPicker(
        "Selected Material",
        "PickTerrainMaterialPopup",
        assetDatabase,
        Asset::GenaAssetType::Material,
        ioSelectedAssetId);
}

[[nodiscard]] const char* GetTerrainAssetDisplayName(const Asset::AssetDatabase* assetDatabase,
                                                     Asset::AssetID assetId,
                                                     char* buffer,
                                                     usize bufferSize)
{
    if (buffer == nullptr || bufferSize == 0u)
    {
        return "None";
    }

    std::snprintf(buffer, bufferSize, "None");
    if (assetDatabase == nullptr || !assetId.IsValid())
    {
        return buffer;
    }

    const Asset::AssetDescriptor* descriptor = assetDatabase->FindByID(assetId);
    if (descriptor == nullptr || descriptor->sourcePath[0] == '\0')
    {
        return buffer;
    }

    std::filesystem::path sourcePath(descriptor->sourcePath);
    const std::string fileName = sourcePath.filename().string();
    std::snprintf(buffer, bufferSize, "%s", fileName.empty() ? descriptor->sourcePath : fileName.c_str());
    return buffer;
}

void DrawTerrainMaterialPreview(void* textureId, Asset::AssetID material, ImVec2 size)
{
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 max(min.x + size.x, min.y + size.y);
    ImGui::InvisibleButton("##TerrainMaterialPreview", size);

    if (textureId != nullptr)
    {
        drawList->AddImage(reinterpret_cast<ImTextureID>(textureId), min, max);
    }
    else
    {
        const u32 seed = static_cast<u32>(material.high ^ material.low);
        const float r = 0.18f + static_cast<float>((seed >> 0u) & 0x3Fu) / 255.0f;
        const float g = 0.18f + static_cast<float>((seed >> 6u) & 0x3Fu) / 255.0f;
        const float b = 0.18f + static_cast<float>((seed >> 12u) & 0x3Fu) / 255.0f;
        drawList->AddRectFilled(min, max, ImGui::GetColorU32(ImVec4(r, g, b, 1.0f)), 5.0f);
        drawList->AddText(ImVec2(min.x + 8.0f, min.y + (size.y - ImGui::GetFontSize()) * 0.5f),
                          ImGui::GetColorU32(ImVec4(0.72f, 0.76f, 0.78f, 1.0f)),
                          "MAT");
    }

    drawList->AddRect(min, max, ImGui::GetColorU32(ImVec4(0.32f, 0.35f, 0.36f, 1.0f)), 5.0f);
}

[[nodiscard]] static Asset::AssetID ResolveFoliageSubMeshMaterialSlot(
    const std::vector<Asset::AssetID>& materialSlots,
    u32 importedSlotIndex,
    u32 invalidImportedSlotIndex,
    u32 subMeshIndex,
    u32 subMeshCount)
{
    if (materialSlots.empty())
    {
        return Asset::AssetID::Invalid();
    }

    const bool hasPerSubMeshAssignments =
        subMeshCount > 0u && materialSlots.size() >= static_cast<usize>(subMeshCount);
    if (hasPerSubMeshAssignments && subMeshIndex < materialSlots.size())
    {
        return materialSlots[subMeshIndex];
    }

    if (importedSlotIndex != invalidImportedSlotIndex && importedSlotIndex < materialSlots.size())
    {
        return materialSlots[importedSlotIndex];
    }

    if (subMeshIndex < materialSlots.size())
    {
        return materialSlots[subMeshIndex];
    }

    return Asset::AssetID::Invalid();
}

[[nodiscard]] bool TryRegisterTextureFromSourceAsset(
    const Asset::AssetDatabase* assetDatabase,
    const char* projectRoot,
    Asset::AssetID textureAssetId,
    Render::Renderer& renderer,
    u32& outTextureIndex);

[[nodiscard]] bool UploadTerrainWeightmapsIfDirty(Render::Renderer& renderer,
                                                  Scene::TerrainComponent& terrain)
{
    static std::unordered_map<Scene::TerrainComponent*, u64> s_lastDescriptorUpdateTick{};
    static std::unordered_map<Scene::TerrainComponent*, u32> s_descriptorUpdateStreak{};
    static u64 s_uploadTick = 0u;
    ++s_uploadTick;

    Scene::RegenerateTerrainEffectiveWeightmaps(terrain);

    if (terrain.effectiveWeightmaps.empty())
    {
        return false;
    }

    bool uploadedAnyWeightmap = false;

    for (u32 weightmapIndex = 0; weightmapIndex < static_cast<u32>(terrain.effectiveWeightmaps.size()); ++weightmapIndex)
    {
        ZoneScopedN("Editor/Terrain/UploadWeightmapIfDirty");
        Scene::TerrainWeightmap& weightmap = terrain.effectiveWeightmaps[weightmapIndex];
        if (!weightmap.dirty)
        {
            continue;
        }

        const u32 width = std::max(weightmap.resolution, 1u);
        const usize texelCount = static_cast<usize>(width) * static_cast<usize>(width);
        if (weightmap.weights.size() < texelCount)
        {
            continue;
        }

        const auto uploadStart = std::chrono::steady_clock::now();

        auto packWeight = [&](usize texelIndex, std::vector<u8>& outPixels)
        {
            const glm::vec4 weight = glm::clamp(weightmap.weights[texelIndex], glm::vec4(0.0f), glm::vec4(1.0f));
            const usize pixelBase = texelIndex * 4u;
            outPixels[pixelBase + 0u] = static_cast<u8>(std::lround(weight.x * 255.0f));
            outPixels[pixelBase + 1u] = static_cast<u8>(std::lround(weight.y * 255.0f));
            outPixels[pixelBase + 2u] = static_cast<u8>(std::lround(weight.z * 255.0f));
            outPixels[pixelBase + 3u] = static_cast<u8>(std::lround(weight.w * 255.0f));
        };

        auto buildFullPixels = [&]() -> std::vector<u8>
        {
            std::vector<u8> pixels{};
            pixels.resize(texelCount * 4u);
            for (usize i = 0; i < texelCount; ++i)
            {
                packWeight(i, pixels);
            }
            return pixels;
        };

        bool uploaded = false;
        bool usedRegionUpload = false;
        u32 uploadX = 0u;
        u32 uploadZ = 0u;
        u32 uploadWidth = width;
        u32 uploadHeight = width;
        usize uploadedBytes = 0u;

        if (!weightmap.gpuTexture.IsValid())
        {
            std::vector<u8> pixels = buildFullPixels();
            uploadedBytes = pixels.size();
            u32 textureIndex = 0u;
            uploaded = renderer.RegisterRuntimeTextureRgba8(
                Span<const u8>(pixels.data(), pixels.size()),
                width,
                width,
                textureIndex,
                false);
            if (uploaded)
            {
                weightmap.gpuTexture = Asset::AssetHandleBase{textureIndex, 1u};
                GEN_LOG_INFO(
                    kLogCategory,
                    "[TerrainPaint] Upload terrain splat texture (weightmap=%u, textureIndex=%u, mode=full, size=%ux%u, region=%ux%u, bytes=%zu).",
                    weightmapIndex,
                    textureIndex,
                    width,
                    width,
                    uploadWidth,
                    uploadHeight,
                    uploadedBytes);
                TracyPlot("Editor/Terrain/UploadBytes", static_cast<int64_t>(uploadedBytes));
                TracyPlot("Editor/Terrain/UploadWidth", static_cast<int64_t>(uploadWidth));
                TracyPlot("Editor/Terrain/UploadHeight", static_cast<int64_t>(uploadHeight));
                TracyPlot("Editor/Terrain/UploadModeFull", static_cast<int64_t>(1));
            }
        }
        else
        {
            const u32 textureIndex = weightmap.gpuTexture.index;
            if (weightmap.dirtyRegionValid)
            {
                const u32 maxCoord = width - 1u;
                const u32 minX = std::min(weightmap.dirtyMinX, maxCoord);
                const u32 minZ = std::min(weightmap.dirtyMinZ, maxCoord);
                const u32 maxX = std::min(weightmap.dirtyMaxX, maxCoord);
                const u32 maxZ = std::min(weightmap.dirtyMaxZ, maxCoord);
                if (minX <= maxX && minZ <= maxZ)
                {
                    uploadX = minX;
                    uploadZ = minZ;
                    uploadWidth = (maxX - minX) + 1u;
                    uploadHeight = (maxZ - minZ) + 1u;

                    const usize regionTexelCount =
                        static_cast<usize>(uploadWidth) * static_cast<usize>(uploadHeight);
                    std::vector<u8> pixels{};
                    pixels.resize(regionTexelCount * 4u);
                    for (u32 row = 0u; row < uploadHeight; ++row)
                    {
                        for (u32 col = 0u; col < uploadWidth; ++col)
                        {
                            const usize srcIndex =
                                static_cast<usize>(uploadZ + row) * static_cast<usize>(width)
                                + static_cast<usize>(uploadX + col);
                            const usize dstIndex =
                                static_cast<usize>(row) * static_cast<usize>(uploadWidth)
                                + static_cast<usize>(col);
                            const glm::vec4 weight = glm::clamp(weightmap.weights[srcIndex], glm::vec4(0.0f), glm::vec4(1.0f));
                            const usize pixelBase = dstIndex * 4u;
                            pixels[pixelBase + 0u] = static_cast<u8>(std::lround(weight.x * 255.0f));
                            pixels[pixelBase + 1u] = static_cast<u8>(std::lround(weight.y * 255.0f));
                            pixels[pixelBase + 2u] = static_cast<u8>(std::lround(weight.z * 255.0f));
                            pixels[pixelBase + 3u] = static_cast<u8>(std::lround(weight.w * 255.0f));
                        }
                    }

                    uploadedBytes = pixels.size();
                    uploaded = renderer.UpdateRuntimeTextureRegionRgba8(
                        textureIndex,
                        Span<const u8>(pixels.data(), pixels.size()),
                        uploadX,
                        uploadZ,
                        uploadWidth,
                        uploadHeight);
                    usedRegionUpload = uploaded;
                }
            }

            if (!uploaded)
            {
                std::vector<u8> pixels = buildFullPixels();
                uploadX = 0u;
                uploadZ = 0u;
                uploadWidth = width;
                uploadHeight = width;
                uploadedBytes = pixels.size();
                uploaded = renderer.UpdateRuntimeTextureRgba8(
                    textureIndex,
                    Span<const u8>(pixels.data(), pixels.size()),
                    width,
                    width);
                usedRegionUpload = false;
            }

            if (uploaded)
            {
                GEN_LOG_INFO(
                    kLogCategory,
                    "[TerrainPaint] Upload terrain splat texture (weightmap=%u, textureIndex=%u, mode=%s, size=%ux%u, region=%ux%u @ (%u,%u), bytes=%zu).",
                    weightmapIndex,
                    textureIndex,
                    usedRegionUpload ? "region" : "full",
                    width,
                    width,
                    uploadWidth,
                    uploadHeight,
                    uploadX,
                    uploadZ,
                    uploadedBytes);
                TracyPlot("Editor/Terrain/UploadBytes", static_cast<int64_t>(uploadedBytes));
                TracyPlot("Editor/Terrain/UploadWidth", static_cast<int64_t>(uploadWidth));
                TracyPlot("Editor/Terrain/UploadHeight", static_cast<int64_t>(uploadHeight));
                TracyPlot("Editor/Terrain/UploadModeFull", static_cast<int64_t>(usedRegionUpload ? 0 : 1));
            }
        }

        if (uploaded)
        {
            uploadedAnyWeightmap = true;
            weightmap.dirty = false;
            Scene::ClearWeightmapDirtyRegion(weightmap);

            const auto uploadEnd = std::chrono::steady_clock::now();
            const auto uploadCpuUs =
                std::chrono::duration_cast<std::chrono::microseconds>(uploadEnd - uploadStart).count();
            TracyPlot("Editor/Terrain/UploadCpuUs", static_cast<int64_t>(uploadCpuUs));
        }
    }

    if (uploadedAnyWeightmap)
    {
        const auto lastTickIt = s_lastDescriptorUpdateTick.find(&terrain);
        u32 streak = 1u;
        if (lastTickIt != s_lastDescriptorUpdateTick.end() && (lastTickIt->second + 1u) == s_uploadTick)
        {
            const auto streakIt = s_descriptorUpdateStreak.find(&terrain);
            if (streakIt != s_descriptorUpdateStreak.end())
            {
                streak = streakIt->second + 1u;
            }
        }

        s_lastDescriptorUpdateTick[&terrain] = s_uploadTick;
        s_descriptorUpdateStreak[&terrain] = streak;
        if (streak >= 60u && (streak % 60u) == 0u)
        {
            GEN_LOG_WARN(
                kLogCategory,
                "[Terrain] Terrain descriptors/weightmaps have updated every editor frame for %u consecutive frames.",
                streak);
        }
    }
    else
    {
        s_descriptorUpdateStreak[&terrain] = 0u;
    }

    return terrain.effectiveWeightmaps[0].gpuTexture.IsValid();
}

[[nodiscard]] static u32 ResolveTerrainLayerAlbedoTextureIndex(
    Runtime::MaterialResolver& materialResolver,
    Render::Renderer& renderer,
    const Asset::AssetDatabase* assetDatabase,
    const char* projectRoot,
    const Scene::MaterialComponent& layerMaterial)
{
    if (!layerMaterial.albedoTextureAssetId.IsValid())
    {
        return Genesis::kInvalidIndex;
    }

    u32 textureIndex = 0u;
    if (materialResolver.TryResolveTextureIndex(layerMaterial.albedoTextureAssetId, renderer, textureIndex))
    {
        return textureIndex;
    }

    u32 sourceFallbackTextureIndex = 0u;
    if (assetDatabase != nullptr
        && projectRoot != nullptr
        && projectRoot[0] != '\0'
        && TryRegisterTextureFromSourceAsset(
            assetDatabase,
            projectRoot,
            layerMaterial.albedoTextureAssetId,
            renderer,
            sourceFallbackTextureIndex))
    {
        materialResolver.PrimeTextureSlot(layerMaterial.albedoTextureAssetId, sourceFallbackTextureIndex);
        return sourceFallbackTextureIndex;
    }

    return Genesis::kInvalidIndex;
}

void PrepareTerrainPaintDrawData(Scene::TerrainComponent& terrain,
                                 Runtime::MaterialResolver& materialResolver,
                                 Render::Renderer& renderer,
                                 const Asset::AssetDatabase* assetDatabase,
                                 const char* projectRoot,
                                 Render::BindlessMeshDrawDesc& draw,
                                 bool disableLayerBlending)
{
    Scene::EnsureTerrainSplatMaps(terrain);

    const u32 maxLayerCount = std::min(
        static_cast<u32>(Scene::TerrainComponent::MaxPaintLayers),
        Render::BindlessMeshDrawDesc::kMaxTerrainPaintLayers);
    u32 terrainLayerSpan = 0u;
    for (u32 layerIndex = 0; layerIndex < maxLayerCount; ++layerIndex)
    {
        if (Scene::IsTerrainRenderChannelUsed(terrain, layerIndex))
        {
            terrainLayerSpan = layerIndex + 1u;
        }
    }

    draw.terrainPaintLayerCount = terrainLayerSpan;
    if (disableLayerBlending)
    {
        draw.terrainPaintLayerCount = std::min(terrainLayerSpan, 1u);
    }
    draw.terrainSplatMapCount = 0u;

    std::fill(
        draw.terrainSplatTextureIndices,
        draw.terrainSplatTextureIndices + Render::BindlessMeshDrawDesc::kMaxTerrainSplatMaps,
        Genesis::kInvalidIndex);
    std::fill(
        draw.terrainLayerAlbedoTextureIndices,
        draw.terrainLayerAlbedoTextureIndices + Render::BindlessMeshDrawDesc::kMaxTerrainPaintLayers,
        Genesis::kInvalidIndex);
    std::fill(
        draw.terrainLayerNormalTextureIndices,
        draw.terrainLayerNormalTextureIndices + Render::BindlessMeshDrawDesc::kMaxTerrainPaintLayers,
        Genesis::kInvalidIndex);
    std::fill(
        draw.terrainLayerOrmTextureIndices,
        draw.terrainLayerOrmTextureIndices + Render::BindlessMeshDrawDesc::kMaxTerrainPaintLayers,
        Genesis::kInvalidIndex);
    std::fill(
        draw.terrainLayerBaseColors,
        draw.terrainLayerBaseColors + Render::BindlessMeshDrawDesc::kMaxTerrainPaintLayers,
        Vec4(0.0f));
    std::fill(
        draw.terrainLayerTiling,
        draw.terrainLayerTiling + Render::BindlessMeshDrawDesc::kMaxTerrainPaintLayers,
        1.0f);

    if (UploadTerrainWeightmapsIfDirty(renderer, terrain)
        && !terrain.effectiveWeightmaps.empty()
        && terrain.effectiveWeightmaps[0].gpuTexture.IsValid())
    {
        draw.terrainSplatMapCount = 1u;
        draw.terrainSplatTextureIndices[0] = terrain.effectiveWeightmaps[0].gpuTexture.index;
    }

    auto resolveTextureAsset = [&](Asset::AssetID textureAssetId, u32& outTextureIndex)
    {
        outTextureIndex = Genesis::kInvalidIndex;
        if (!textureAssetId.IsValid())
        {
            return;
        }

        u32 resolvedTextureIndex = 0u;
        if (materialResolver.TryResolveTextureIndex(textureAssetId, renderer, resolvedTextureIndex))
        {
            outTextureIndex = resolvedTextureIndex;
        }
    };

    bool assignedFallbackMaterial = false;
    for (u32 layerIndex = 0; layerIndex < maxLayerCount; ++layerIndex)
    {
        if (disableLayerBlending && layerIndex > 0u)
        {
            continue;
        }

        const Scene::TerrainMaterialLayer& layer = terrain.paintLayers[layerIndex];
        const bool paintLayerUsed = Scene::IsTerrainRenderChannelUsed(terrain, layerIndex);
        draw.terrainLayerTiling[layerIndex] = Scene::ResolveTerrainRenderLayerTiling(terrain, layerIndex);

        bool materialResolved = false;
        bool hasMaterialAsset = false;

        if (terrain.paintLayerUsed[layerIndex]
            && layer.type == Scene::TerrainLayerType::ManualPaint
            && (layer.weightmapIndex != 0u || layer.channelIndex != layerIndex))
        {
            GEN_LOG_WARN(
                kLogCategory,
                "[TerrainPaint] Unexpected layer mapping in draw prep. slot=%u weightmap=%u channel=%u (expected 0/%u).",
                layerIndex,
                layer.weightmapIndex,
                layer.channelIndex,
                layerIndex);
        }

        if (paintLayerUsed && layer.visible)
        {
            // Keep unresolved visible layers distinct so missing slots are obvious and never white-by-default.
            draw.terrainLayerBaseColors[layerIndex] = GetTerrainLayerDebugColor(layerIndex);

            const Asset::AssetID renderLayerMaterial = Scene::ResolveTerrainRenderLayerMaterial(terrain, layerIndex);
            hasMaterialAsset = renderLayerMaterial.IsValid();
            if (hasMaterialAsset)
            {
                Scene::MaterialComponent layerMaterial{};
                materialResolved = materialResolver.TryResolveMaterialAsset(renderLayerMaterial, layerMaterial);
                if (materialResolved)
                {
                    Vec4 terrainLayerBaseColor = layerMaterial.baseColor;
                    // Terrain layer blending is opaque; do not gate visibility on imported base alpha.
                    terrainLayerBaseColor.w = 1.0f;
                    draw.terrainLayerBaseColors[layerIndex] = terrainLayerBaseColor;

                    u32 albedoTextureIndex = Genesis::kInvalidIndex;
                    if (layerMaterial.albedoTextureAssetId.IsValid())
                    {
                        albedoTextureIndex = ResolveTerrainLayerAlbedoTextureIndex(
                            materialResolver,
                            renderer,
                            assetDatabase,
                            projectRoot,
                            layerMaterial);
                    }
                    else if (layerMaterial.textureIndex != Genesis::kInvalidIndex)
                    {
                        albedoTextureIndex = layerMaterial.textureIndex;
                    }
                    draw.terrainLayerAlbedoTextureIndices[layerIndex] = albedoTextureIndex;

                    if (layerMaterial.normalTextureAssetId.IsValid())
                    {
                        resolveTextureAsset(layerMaterial.normalTextureAssetId, draw.terrainLayerNormalTextureIndices[layerIndex]);
                    }
                    else
                    {
                        resolveTextureAsset(layer.normalTexture, draw.terrainLayerNormalTextureIndices[layerIndex]);
                    }
                    resolveTextureAsset(layer.ormTexture, draw.terrainLayerOrmTextureIndices[layerIndex]);

                    if (!assignedFallbackMaterial)
                    {
                        if (albedoTextureIndex != Genesis::kInvalidIndex)
                        {
                            draw.textureIndex = albedoTextureIndex;
                        }
                        draw.uvTiling = Vec2(draw.terrainLayerTiling[layerIndex], draw.terrainLayerTiling[layerIndex]);
                        draw.roughness = layerMaterial.roughness;
                        draw.specular = layerMaterial.specular;
                        draw.metallic = layerMaterial.metallic;
                        assignedFallbackMaterial = true;
                    }
                }
            }
        }

    }
}

// Runtime cache: parsed mesh views keyed by runtime mesh handle key.
// Invalidated on completed reimports and editor shutdown.
struct CachedMeshView
{
    std::vector<u8>    ownedBytes{};
    Asset::GenaMeshView mesh{};
    Scene::Skeleton    skeleton{};
    std::vector<Scene::AnimationClip> clips{};
    bool               hasSkeletalData = false;
    bool               valid = false;
};

struct CachedAnimationView
{
    std::vector<u8>          ownedBytes{};
    Asset::GenaAnimationView animation{};
    Scene::Skeleton          skeleton{};
    std::vector<Scene::AnimationClip> clips{};
    bool                     hasSkeletalData = false;
    bool                     valid = false;
};

static std::unordered_map<u64, CachedMeshView> s_meshViewCache;
static std::unordered_map<u64, CachedAnimationView> s_animationViewCache;

[[nodiscard]] static std::filesystem::path ResolveMeshRuntimePath(const char* runtimePath)
{
    if (runtimePath == nullptr || runtimePath[0] == '\0')
    {
        return {};
    }

    std::filesystem::path direct(runtimePath);
    if (direct.is_absolute() && std::filesystem::exists(direct))
    {
        return direct;
    }

    std::filesystem::path probe = std::filesystem::current_path();
    for (u32 i = 0; i < 8u; ++i)
    {
        const std::filesystem::path candidate = probe / direct;
        if (std::filesystem::exists(candidate))
        {
            return candidate;
        }

        if (!probe.has_parent_path())
        {
            break;
        }
        probe = probe.parent_path();
    }

    return direct;
}

[[nodiscard]] static bool TryResolveMeshBoundsFromDescriptor(const Asset::AssetDescriptor& descriptor,
                                                             Vec3& outCenter,
                                                             Vec3& outHalfExtents)
{
    outCenter = Vec3::Zero();
    outHalfExtents = Vec3(0.5f);

    std::filesystem::path runtimePath = ResolveMeshRuntimePath(descriptor.runtimePath);
    if (runtimePath.empty() || !std::filesystem::exists(runtimePath))
    {
        return false;
    }

    std::ifstream file(runtimePath, std::ios::binary | std::ios::ate);
    if (!file.is_open())
    {
        return false;
    }

    const std::streamsize size = file.tellg();
    if (size <= 0)
    {
        return false;
    }

    std::vector<u8> bytes(static_cast<usize>(size));
    file.seekg(0, std::ios::beg);
    if (!file.read(reinterpret_cast<char*>(bytes.data()), size))
    {
        return false;
    }

    const auto docResult = Asset::ParseGenaDocument(Span<const u8>(bytes.data(), bytes.size()));
    if (docResult.IsError())
    {
        return false;
    }

    const auto meshResult = Asset::ParseGenaMesh(docResult.Value());
    if (meshResult.IsError())
    {
        return false;
    }

    const Asset::GenaMeshView meshView = meshResult.Value();
    if (meshView.subMeshCount == 0 || !meshView.HasSubMeshBounds())
    {
        return false;
    }

    AABB bounds{};
    for (u32 subMeshIndex = 0; subMeshIndex < meshView.subMeshCount; ++subMeshIndex)
    {
        bounds.Expand(meshView.GetSubMeshBounds(subMeshIndex));
    }

    if (!bounds.IsValid())
    {
        return false;
    }

    outCenter = bounds.Center();
    outHalfExtents = bounds.Extents();
    return true;
}

static void HydrateMeshCollisionMetadata(ECS::Registry& registry,
                                         const Asset::AssetDatabase* assetDatabase)
{
    if (assetDatabase == nullptr)
    {
        return;
    }

    ECS::Query<ECS::Read<Scene::MeshComponent>> meshQuery(registry);
    meshQuery.ForEachWithEntity([&](ECS::Entity entity, const Scene::MeshComponent& mesh)
    {
        if (!mesh.meshAssetId.IsValid())
        {
            return;
        }

        const Asset::AssetDescriptor* descriptor = assetDatabase->FindByID(mesh.meshAssetId);
        if (descriptor == nullptr || descriptor->assetType != Asset::GenaAssetType::Mesh)
        {
            return;
        }

        Vec3 centerOffset = Vec3::Zero();
        Vec3 halfExtents = Vec3(0.5f);
        static_cast<void>(TryResolveMeshBoundsFromDescriptor(*descriptor, centerOffset, halfExtents));
        halfExtents = Vec3::Max(halfExtents, Vec3(0.001f));

        Physics::ColliderComponent* collider = registry.TryGetComponent<Physics::ColliderComponent>(entity);
        if (collider == nullptr)
        {
            if (!descriptor->meshSettings.generateCollisions)
            {
                return;
            }

            Physics::ColliderComponent generated{};
            generated.type = Physics::ColliderType::Mesh;
            generated.centerOffset = centerOffset;
            generated.useMeshBounds = true;
            generated.meshBoundsHalfExtents = halfExtents;
            generated.halfExtents = halfExtents;
            std::snprintf(generated.meshRuntimePath,
                          sizeof(generated.meshRuntimePath),
                          "%s",
                          descriptor->runtimePath);
            generated.dirty = true;
            registry.AddComponent<Physics::ColliderComponent>(entity, generated);
            return;
        }

        if (collider->type != Physics::ColliderType::Mesh)
        {
            return;
        }

        collider->centerOffset = centerOffset;
        collider->useMeshBounds = true;
        collider->meshBoundsHalfExtents = halfExtents;
        collider->halfExtents = halfExtents;
        std::snprintf(collider->meshRuntimePath,
                      sizeof(collider->meshRuntimePath),
                      "%s",
                      descriptor->runtimePath);
        collider->dirty = true;
    });
}

struct RuntimeParticleInstance
{
    Vec3 position = Vec3::Zero();
    Vec3 velocity = Vec3::Zero();
    Vec3 gravity = Vec3::Zero();
    Vec4 startColor = Vec4::One();
    Vec4 endColor = Vec4::One();
    f32 startSize = 0.1f;
    f32 endSize = 0.1f;
    f32 age = 0.0f;
    f32 lifetime = 1.0f;
    bool localSpace = false;
};

struct ParticleEmitterRuntimeState
{
    f32 simTime = 0.0f;
    f32 spawnAccumulator = 0.0f;
    u32 spawnCounter = 0;
    std::vector<RuntimeParticleInstance> aliveParticles{};
};

struct ParticleSpawnSample
{
    Vec3 localPosition = Vec3::Zero();
    Vec3 localDirection = Vec3::Up();
};

static std::unordered_map<u64, ParticleEmitterRuntimeState> s_particleEmitterRuntimeStates;

[[nodiscard]] static u64 BuildParticleEmitterRuntimeKey(ECS::Entity entity)
{
    return (static_cast<u64>(entity.generation) << 32ull) | static_cast<u64>(entity.index);
}

[[nodiscard]] static ECS::Entity FindAttachedOrbitCameraEntity(ECS::Registry& registry, ECS::Entity child)
{
    if (!child.IsValid())
    {
        return ECS::Entity::Invalid();
    }

    ECS::Entity current = child;
    for (i32 depth = 0; depth < 256 && current.IsValid(); ++depth)
    {
        if (registry.TryGetComponent<Gameplay::OrbitCameraComponent>(current) != nullptr)
        {
            return current;
        }

        const Scene::TransformComponent* transform = registry.TryGetComponent<Scene::TransformComponent>(current);
        if (transform == nullptr || !transform->parent.IsValid() || transform->parent == current)
        {
            break;
        }

        current = transform->parent;
    }

    return ECS::Entity::Invalid();
}

[[nodiscard]] static u32 HashParticleSeed(u32 value)
{
    value ^= value >> 16u;
    value *= 0x7feb352du;
    value ^= value >> 15u;
    value *= 0x846ca68bu;
    value ^= value >> 16u;
    return value;
}

[[nodiscard]] static f32 ParticleRandomUnit(u32 seed)
{
    const u32 hashed = HashParticleSeed(seed);
    return static_cast<f32>(hashed & 0x00ffffffu) / 16777215.0f;
}

[[nodiscard]] static f32 ParticleRandomRange(u32 seed, f32 minValue, f32 maxValue)
{
    return minValue + ((maxValue - minValue) * ParticleRandomUnit(seed));
}

[[nodiscard]] static Vec3 GenerateParticleLocalDirection(u32 seed)
{
    const f32 theta = ParticleRandomUnit(seed ^ 0x9e3779b9u) * Genesis::kTwoPi;
    const f32 y = 0.35f + (ParticleRandomUnit(seed ^ 0x68bc21ebu) * 0.65f);
    const f32 radial = std::sqrt(std::max(0.0f, 1.0f - (y * y)));
    const Vec3 direction(radial * std::cos(theta), y, radial * std::sin(theta));
    const Vec3 normalized = direction.NormalizedSafe();
    return normalized.LengthSquared() > kEpsilon ? normalized : Vec3::Up();
}

[[nodiscard]] static ParticleSpawnSample GenerateParticleSpawnSample(const Scene::ParticleSystemComponent& particleSystem,
                                                                    u32 seedBase)
{
    ParticleSpawnSample sample{};

    switch (particleSystem.shapeType)
    {
        case Scene::ParticleShapeType::Cone:
        {
            const f32 coneLength = std::max(particleSystem.coneLength, 0.001f);
            const f32 coneRadius = std::max(particleSystem.coneRadius, 0.001f);
            const f32 angleRad = DegToRad(std::max(0.0f, std::min(particleSystem.coneAngleDegrees, 89.0f)));

            const f32 h = particleSystem.coneEmitFromVolume
                ? ParticleRandomRange(seedBase ^ 0x4d2c6dfbu, 0.0f, coneLength)
                : coneLength;
            const f32 ringRadiusAtHeight = coneRadius * (h / coneLength);
            const f32 radial = std::sqrt(ParticleRandomUnit(seedBase ^ 0x7f4a7c15u)) * ringRadiusAtHeight;
            const f32 theta = ParticleRandomUnit(seedBase ^ 0x85ebca6bu) * Genesis::kTwoPi;

            sample.localPosition = Vec3(std::cos(theta) * radial,
                                        h,
                                        std::sin(theta) * radial);

            const f32 dirTheta = ParticleRandomUnit(seedBase ^ 0xc2b2ae35u) * Genesis::kTwoPi;
            const f32 sinA = std::sin(angleRad);
            const f32 cosA = std::cos(angleRad);
            sample.localDirection = Vec3(std::cos(dirTheta) * sinA,
                                         cosA,
                                         std::sin(dirTheta) * sinA).NormalizedSafe();
            break;
        }
        case Scene::ParticleShapeType::Sphere:
        {
            const f32 radius = std::max(particleSystem.sphereRadius, 0.001f);
            const f32 y = ParticleRandomRange(seedBase ^ 0x27d4eb2fu, -1.0f, 1.0f);
            const f32 theta = ParticleRandomUnit(seedBase ^ 0x165667b1u) * Genesis::kTwoPi;
            const f32 ring = std::sqrt(std::max(0.0f, 1.0f - (y * y)));
            const Vec3 dir(std::cos(theta) * ring, y, std::sin(theta) * ring);
            const f32 distance = particleSystem.sphereEmitFromVolume
                ? (radius * std::cbrt(ParticleRandomUnit(seedBase ^ 0x9e3779b9u)))
                : radius;
            sample.localDirection = dir.NormalizedSafe();
            sample.localPosition = sample.localDirection * distance;
            break;
        }
        case Scene::ParticleShapeType::Box:
        {
            const Vec3 extents(
                std::max(particleSystem.boxExtents.x, 0.0f),
                std::max(particleSystem.boxExtents.y, 0.0f),
                std::max(particleSystem.boxExtents.z, 0.0f));

            sample.localPosition = Vec3(
                ParticleRandomRange(seedBase ^ 0x243f6a88u, -extents.x, extents.x),
                ParticleRandomRange(seedBase ^ 0x85a308d3u, -extents.y, extents.y),
                ParticleRandomRange(seedBase ^ 0x13198a2eu, -extents.z, extents.z));
            sample.localDirection = sample.localPosition.NormalizedSafe();
            break;
        }
        case Scene::ParticleShapeType::Cylinder:
        {
            const f32 radius = std::max(particleSystem.cylinderRadius, 0.001f);
            const f32 height = std::max(particleSystem.cylinderHeight, 0.001f);
            const f32 theta = ParticleRandomUnit(seedBase ^ 0xa4093822u) * Genesis::kTwoPi;
            const f32 radial = particleSystem.cylinderEmitFromVolume
                ? (std::sqrt(ParticleRandomUnit(seedBase ^ 0x299f31d0u)) * radius)
                : radius;
            const f32 y = ParticleRandomRange(seedBase ^ 0x082efa98u, -height * 0.5f, height * 0.5f);
            sample.localPosition = Vec3(std::cos(theta) * radial,
                                        y,
                                        std::sin(theta) * radial);
            sample.localDirection = Vec3(std::cos(theta), 0.15f, std::sin(theta)).NormalizedSafe();
            break;
        }
        case Scene::ParticleShapeType::Hemisphere:
        {
            const f32 radius = std::max(particleSystem.hemisphereRadius, 0.001f);
            const f32 y = ParticleRandomUnit(seedBase ^ 0x452821e6u);
            const f32 theta = ParticleRandomUnit(seedBase ^ 0x38d01377u) * Genesis::kTwoPi;
            const f32 ring = std::sqrt(std::max(0.0f, 1.0f - (y * y)));
            const Vec3 dir(std::cos(theta) * ring, y, std::sin(theta) * ring);
            const f32 distance = particleSystem.hemisphereEmitFromVolume
                ? (radius * std::cbrt(ParticleRandomUnit(seedBase ^ 0xbe5466cfu)))
                : radius;
            sample.localDirection = dir.NormalizedSafe();
            sample.localPosition = sample.localDirection * distance;
            break;
        }
        default:
            sample.localDirection = GenerateParticleLocalDirection(seedBase ^ 0x36ac13fdu);
            sample.localPosition = Vec3::Zero();
            break;
    }

    if (sample.localDirection.LengthSquared() <= kEpsilon)
    {
        sample.localDirection = Vec3::Up();
    }

    return sample;
}

static void EvaluateTransformHierarchyImmediate(ECS::Registry& registry)
{
    ECS::Query<ECS::Write<Scene::TransformComponent>> transformQuery(registry);

    std::vector<Scene::TransformComponent*> transforms{};
    std::unordered_map<ECS::Entity, u32, ECS::EntityHash> entityToIndex{};

    transformQuery.ForEachWithEntity([&](ECS::Entity entity, Scene::TransformComponent& transform)
    {
        const u32 index = static_cast<u32>(transforms.size());
        transforms.push_back(&transform);
        entityToIndex[entity] = index;
    });

    if (transforms.empty())
    {
        return;
    }

    auto computeHierarchyDepth = [&](u32 index)
    {
        u16 depth = 0;
        ECS::Entity parent = transforms[index]->parent;
        u32 guard = 0;

        while (parent.IsValid())
        {
            const auto parentIt = entityToIndex.find(parent);
            if (parentIt == entityToIndex.end())
            {
                break;
            }

            ++depth;
            parent = transforms[parentIt->second]->parent;

            ++guard;
            if (guard > 2048u)
            {
                break;
            }
        }

        return depth;
    };

    std::vector<u8> worldChanged(transforms.size(), 0u);
    u16 maxDepth = 0;

    for (u32 i = 0; i < static_cast<u32>(transforms.size()); ++i)
    {
        Scene::TransformComponent& transform = *transforms[i];
        transform.hierarchyDepth = computeHierarchyDepth(i);
        if (transform.hierarchyDepth > maxDepth)
        {
            maxDepth = transform.hierarchyDepth;
        }
    }

    for (u16 depth = 0; depth <= maxDepth; ++depth)
    {
        for (u32 i = 0; i < static_cast<u32>(transforms.size()); ++i)
        {
            Scene::TransformComponent& transform = *transforms[i];
            if (transform.hierarchyDepth != depth)
            {
                continue;
            }

            const auto parentIt =
                transform.parent.IsValid() ? entityToIndex.find(transform.parent) : entityToIndex.end();
            const bool hasParent = (parentIt != entityToIndex.end());
            const bool parentChanged = hasParent && (worldChanged[parentIt->second] != 0u);

            if (!transform.dirty && !parentChanged)
            {
                continue;
            }

            const Mat4x4 newLocalMatrix = Mat4x4::TRS(
                transform.localPosition,
                transform.localRotation,
                transform.localScale);

            Mat4x4 newWorldMatrix = Mat4x4::Identity();
            if (hasParent)
            {
                newWorldMatrix = transforms[parentIt->second]->worldMatrix * newLocalMatrix;
            }
            else
            {
                newWorldMatrix = newLocalMatrix;
            }

            const bool localChanged = !transform.localMatrix.ApproxEqual(newLocalMatrix);
            const bool worldChangedNow = !transform.worldMatrix.ApproxEqual(newWorldMatrix);

            if (localChanged)
            {
                transform.localMatrix = newLocalMatrix;
            }
            if (worldChangedNow)
            {
                transform.worldMatrix = newWorldMatrix;
            }

            transform.dirty = false;
            if (localChanged || worldChangedNow)
            {
                ++transform.version;
                worldChanged[i] = 1u;
            }
        }
    }
}

[[nodiscard]] static Mat4x4 BuildBillboardPlaneModel(const Vec3& worldPosition,
                                                      f32 size,
                                                      const Vec3& cameraPosition)
{
    const Vec3 toCamera = Vec3(cameraPosition - worldPosition);
    Vec3 forward = toCamera.NormalizedSafe();
    if (forward.LengthSquared() <= kEpsilon)
    {
        forward = Vec3::Forward();
    }

    Vec3 upReference = Vec3::Up();
    if (std::fabs(Dot(forward, upReference)) > 0.98f)
    {
        upReference = Vec3::Forward();
    }

    Vec3 right = Cross(upReference, forward).NormalizedSafe();
    if (right.LengthSquared() <= kEpsilon)
    {
        right = Vec3::Right();
    }

    Vec3 up = Cross(forward, right).NormalizedSafe();
    if (up.LengthSquared() <= kEpsilon)
    {
        up = Vec3::Up();
    }

    const Vec3 c0 = right * size;
    const Vec3 c1 = forward * size;
    const Vec3 c2 = up * size;

    return Mat4x4(
        c0.x, c1.x, c2.x, worldPosition.x,
        c0.y, c1.y, c2.y, worldPosition.y,
        c0.z, c1.z, c2.z, worldPosition.z,
        0.0f, 0.0f, 0.0f, 1.0f);
}

[[nodiscard]] static bool EnsureDefaultSoftParticleTexture(Render::Renderer& renderer,
                                                           u32& outTextureIndex)
{
    static bool s_registered = false;
    static u32 s_textureIndex = 0;

    if (s_registered)
    {
        outTextureIndex = s_textureIndex;
        return true;
    }

    constexpr u32 kSize = 64u;
    std::vector<u8> pixels(static_cast<usize>(kSize) * static_cast<usize>(kSize) * 4u, 0u);
    for (u32 y = 0; y < kSize; ++y)
    {
        for (u32 x = 0; x < kSize; ++x)
        {
            const f32 nx = ((static_cast<f32>(x) + 0.5f) / static_cast<f32>(kSize)) * 2.0f - 1.0f;
            const f32 ny = ((static_cast<f32>(y) + 0.5f) / static_cast<f32>(kSize)) * 2.0f - 1.0f;
            const f32 distance = std::sqrt(nx * nx + ny * ny);

            const f32 edge0 = 1.0f;
            const f32 edge1 = 0.2f;
            const f32 t = Clamp((edge0 - distance) / (edge0 - edge1), 0.0f, 1.0f);
            const f32 alpha = t * t * (3.0f - 2.0f * t);

            const usize base = (static_cast<usize>(y) * static_cast<usize>(kSize) + static_cast<usize>(x)) * 4u;
            pixels[base + 0] = 255u;
            pixels[base + 1] = 255u;
            pixels[base + 2] = 255u;
            pixels[base + 3] = static_cast<u8>(Clamp(alpha, 0.0f, 1.0f) * 255.0f);
        }
    }

    if (!renderer.RegisterRuntimeTextureRgba8(
            Span<const u8>(pixels.data(), pixels.size()),
            kSize,
            kSize,
            s_textureIndex))
    {
        return false;
    }

    s_registered = true;
    outTextureIndex = s_textureIndex;
    return true;
}

static void UpdateParticleEmitterRuntimeState(const Scene::ParticleSystemComponent& particleSystem,
                                              const Scene::TransformComponent& transform,
                                              f32 deltaTime,
                                              ParticleEmitterRuntimeState& ioState)
{
    const f32 dt = std::max(deltaTime, 0.0f);

    for (usize i = 0; i < ioState.aliveParticles.size();)
    {
        RuntimeParticleInstance& particle = ioState.aliveParticles[i];
        if (particleSystem.playing)
        {
            particle.age += dt;
            particle.velocity = particle.velocity + (particle.gravity * dt);
            particle.position = particle.position + (particle.velocity * dt);
        }

        if (particle.age >= particle.lifetime)
        {
            ioState.aliveParticles[i] = ioState.aliveParticles.back();
            ioState.aliveParticles.pop_back();
            continue;
        }

        ++i;
    }

    if (!particleSystem.playing || particleSystem.maxParticles == 0u || dt <= 0.0f)
    {
        return;
    }

    ioState.simTime += dt;

    const f32 emissionRate = std::max(particleSystem.emissionRate, 0.0f);
    if (emissionRate <= kEpsilon)
    {
        return;
    }

    const f32 clampedDuration = std::max(particleSystem.duration, 0.0f);
    if (!particleSystem.looping)
    {
        if (clampedDuration <= kEpsilon || ioState.simTime > clampedDuration)
        {
            return;
        }
    }

    ioState.spawnAccumulator += emissionRate * dt;
    u32 spawnCount = static_cast<u32>(ioState.spawnAccumulator);
    if (spawnCount == 0u)
    {
        return;
    }
    ioState.spawnAccumulator -= static_cast<f32>(spawnCount);

    const u32 maxParticles = particleSystem.maxParticles;
    const u32 aliveCount = static_cast<u32>(ioState.aliveParticles.size());
    const u32 availableSlots = maxParticles > aliveCount ? (maxParticles - aliveCount) : 0u;
    spawnCount = std::min(spawnCount, availableSlots);
    if (spawnCount == 0u)
    {
        return;
    }

    ioState.aliveParticles.reserve(maxParticles);

    const f32 minLifetime = std::max(0.01f, std::min(particleSystem.lifetimeMin, particleSystem.lifetimeMax));
    const f32 maxLifetime = std::max(minLifetime, std::max(particleSystem.lifetimeMin, particleSystem.lifetimeMax));
    const f32 speedRandomness = std::max(particleSystem.speedRandomness, 0.0f);

    for (u32 i = 0; i < spawnCount; ++i)
    {
        const u32 spawnId = ioState.spawnCounter++;
        const u32 seedBase = particleSystem.randomSeed ^ (spawnId * 747796405u + 2891336453u);

        const f32 lifetime = std::max(0.01f, ParticleRandomRange(seedBase ^ 0xa511e9b3u, minLifetime, maxLifetime));
        const f32 speedScale = 1.0f + ParticleRandomRange(seedBase ^ 0x63d83595u, -speedRandomness, speedRandomness);
        const f32 speed = std::max(0.0f, particleSystem.startSpeed * speedScale);

        const ParticleSpawnSample spawnSample = GenerateParticleSpawnSample(particleSystem, seedBase);

        RuntimeParticleInstance particle{};
        particle.lifetime = lifetime;
        particle.startSize = std::max(0.001f, particleSystem.startSize);
        particle.endSize = std::max(0.001f, particleSystem.endSize);
        particle.startColor = particleSystem.startColor;
        particle.endColor = particleSystem.endColor;
        particle.localSpace = !particleSystem.worldSpace;

        if (particle.localSpace)
        {
            particle.position = spawnSample.localPosition;
            particle.velocity = spawnSample.localDirection * speed;
            particle.gravity = particleSystem.gravity;
        }
        else
        {
            Vec3 worldDirection = transform.worldMatrix.TransformDirection(spawnSample.localDirection).NormalizedSafe();
            if (worldDirection.LengthSquared() <= kEpsilon)
            {
                worldDirection = Vec3::Up();
            }

            particle.position = transform.worldMatrix.TransformPoint(spawnSample.localPosition);
            particle.velocity = worldDirection * speed;
            particle.gravity = particleSystem.gravity;
        }

        ioState.aliveParticles.push_back(particle);
    }
}

[[nodiscard]] ECS::Entity FindFirstRenderSettingsEntity(ECS::Registry& registry)
{
    ECS::Entity entity = ECS::Entity::Invalid();
    ECS::Query<ECS::Read<Scene::RenderSettingsComponent>> query(registry);
    query.ForEachWithEntity([&](ECS::Entity e, const Scene::RenderSettingsComponent&)
    {
        if (!entity.IsValid())
        {
            entity = e;
        }
    });
    return entity;
}

[[nodiscard]] ECS::Entity FindFirstPostProcessSettingsEntity(ECS::Registry& registry)
{
    ECS::Entity entity = ECS::Entity::Invalid();
    ECS::Query<ECS::Read<Scene::PostProcessSettingsComponent>> query(registry);
    query.ForEachWithEntity([&](ECS::Entity e, const Scene::PostProcessSettingsComponent&)
    {
        if (!entity.IsValid())
        {
            entity = e;
        }
    });
    return entity;
}

void EnsureSceneSettingsEntities(ECS::Registry& registry)
{
    if (!FindFirstRenderSettingsEntity(registry).IsValid())
    {
        ECS::Entity settingsEntity = registry.CreateEntity();
        registry.AddComponent<Scene::RenderSettingsComponent>(settingsEntity, Scene::RenderSettingsComponent{});
    }

    if (!FindFirstPostProcessSettingsEntity(registry).IsValid())
    {
        ECS::Entity settingsEntity = registry.CreateEntity();
        registry.AddComponent<Scene::PostProcessSettingsComponent>(
            settingsEntity,
            Scene::PostProcessSettingsComponent{});
    }
}

[[nodiscard]] static Physics::ColliderComponent BuildDefaultPrimitiveCollider(Scene::MeshGeometryType type)
{
    Physics::ColliderComponent collider{};
    switch (type)
    {
        case Scene::MeshGeometryType::Cube:
            collider.type = Physics::ColliderType::Box;
            collider.halfExtents = Vec3(0.5f);
            break;
        case Scene::MeshGeometryType::Sphere:
            collider.type = Physics::ColliderType::Sphere;
            collider.radius = 0.5f;
            break;
        case Scene::MeshGeometryType::Capsule:
            collider.type = Physics::ColliderType::Capsule;
            collider.radius = 0.5f;
            collider.height = 2.0f;
            break;
        case Scene::MeshGeometryType::Plane:
            collider.type = Physics::ColliderType::Plane;
            collider.planeExtents = Vec3(0.5f, 0.05f, 0.5f);
            break;
        case Scene::MeshGeometryType::TerrainPatch:
            collider.type = Physics::ColliderType::Plane;
            collider.centerOffset = Vec3(0.5f, 0.0f, 0.5f);
            collider.planeExtents = Vec3(0.5f, 0.05f, 0.5f);
            break;
        default:
            collider.type = Physics::ColliderType::Box;
            collider.halfExtents = Vec3(0.5f);
            break;
    }

    return collider;
}

[[nodiscard]] bool TryParseMeshViewFromOwnedBytes(std::vector<u8>& ownedBytes,
                                                  Asset::GenaMeshView& outMesh,
                                                  bool& outValid)
{
    ZoneScopedN("Editor/ParseMeshViewFromOwnedBytes");
    ZoneValue(static_cast<uint64_t>(ownedBytes.size()));

    outMesh = Asset::GenaMeshView{};
    outValid = false;

    if (ownedBytes.empty())
    {
        return false;
    }

    const auto docResult = Asset::ParseGenaDocument(
        Span<const u8>(ownedBytes.data(), ownedBytes.size()));
    if (docResult.IsError())
    {
        return false;
    }

    const auto meshResult = Asset::ParseGenaMesh(docResult.Value());
    if (meshResult.IsError())
    {
        return false;
    }

    outMesh = meshResult.Value();
    outValid = true;
    return true;
}

[[nodiscard]] bool TryParseAnimationViewFromOwnedBytes(std::vector<u8>& ownedBytes,
                                                       Asset::GenaAnimationView& outAnimation,
                                                       bool& outValid)
{
    outAnimation = Asset::GenaAnimationView{};
    outValid = false;

    if (ownedBytes.empty())
    {
        return false;
    }

    const auto docResult = Asset::ParseGenaDocument(
        Span<const u8>(ownedBytes.data(), ownedBytes.size()));
    if (docResult.IsError())
    {
        return false;
    }

    const auto animationResult = Asset::ParseGenaAnimation(docResult.Value());
    if (animationResult.IsError())
    {
        return false;
    }

    outAnimation = animationResult.Value();
    outValid = true;
    return true;
}

[[nodiscard]] Mat4x4 BuildMat4FromArray(const float* values)
{
    if (values == nullptr)
    {
        return Mat4x4::Identity();
    }

    return Mat4x4(
        values[0], values[1], values[2], values[3],
        values[4], values[5], values[6], values[7],
        values[8], values[9], values[10], values[11],
        values[12], values[13], values[14], values[15]);
}

[[nodiscard]] bool ReadCStringAtOffset(
    Span<const u8> table,
    u32 offset,
    std::string& outText)
{
    outText.clear();
    if (table.Data() == nullptr || offset >= table.Size())
    {
        return false;
    }

    const char* start = reinterpret_cast<const char*>(table.Data() + offset);
    const usize maxLen = table.Size() - static_cast<usize>(offset);
    usize len = 0;
    while (len < maxLen && start[len] != '\0')
    {
        ++len;
    }

    if (len == maxLen)
    {
        return false;
    }

    outText.assign(start, len);
    return true;
}

[[nodiscard]] bool TryParseSkeletalDataFromPackedSections(
    Asset::AssetID clipAssetId,
    u32 skeletonBoneCount,
    Span<const u8> skeletonData,
    u32 animationClipCount,
    Span<const u8> animationData,
    Scene::Skeleton& outSkeleton,
    std::vector<Scene::AnimationClip>& outClips)
{
    outSkeleton = Scene::Skeleton{};
    outClips.clear();

    if (skeletonBoneCount == 0
        || skeletonData.Data() == nullptr
        || skeletonData.Size() < (static_cast<usize>(skeletonBoneCount) * sizeof(Asset::GenaSkeletonBone)))
    {
        return false;
    }

    const usize boneTableBytes = static_cast<usize>(skeletonBoneCount) * sizeof(Asset::GenaSkeletonBone);

    const Span<const u8> skeletonStrings(
        skeletonData.Data() + boneTableBytes,
        skeletonData.Size() - boneTableBytes);

    outSkeleton.bones.resize(skeletonBoneCount);
    for (u32 i = 0; i < skeletonBoneCount; ++i)
    {
        Asset::GenaSkeletonBone packed{};
        std::memcpy(
            &packed,
            skeletonData.Data() + (static_cast<usize>(i) * sizeof(Asset::GenaSkeletonBone)),
            sizeof(Asset::GenaSkeletonBone));

        std::string boneName;
        if (!ReadCStringAtOffset(skeletonStrings, packed.nameOffset, boneName))
        {
            boneName = std::string("Bone_") + std::to_string(i);
        }

        Scene::SkeletonBone bone{};
        bone.name = boneName;
        bone.parentIndex = packed.parentIndex;
        bone.bindLocalTransform.translation = Vec3(
            packed.bindTranslation[0],
            packed.bindTranslation[1],
            packed.bindTranslation[2]);
        bone.bindLocalTransform.rotation = Quat(
            packed.bindRotation[0],
            packed.bindRotation[1],
            packed.bindRotation[2],
            packed.bindRotation[3]).Normalized();
        bone.bindLocalTransform.scale = Vec3(
            packed.bindScale[0],
            packed.bindScale[1],
            packed.bindScale[2]);
        bone.inverseBindPose = BuildMat4FromArray(packed.inverseBindPose);
        outSkeleton.bones[i] = std::move(bone);
    }

    if (animationClipCount == 0 || animationData.Data() == nullptr)
    {
        return true;
    }

    const usize clipTableBytes = static_cast<usize>(animationClipCount) * sizeof(Asset::GenaAnimationClip);
    if (animationData.Size() < clipTableBytes)
    {
        return true;
    }

    std::vector<Asset::GenaAnimationClip> clipMetas(animationClipCount);
    std::memcpy(clipMetas.data(), animationData.Data(), clipTableBytes);

    u32 maxChannelByte = 0;
    for (const Asset::GenaAnimationClip& clipMeta : clipMetas)
    {
        const u64 clipEnd = static_cast<u64>(clipMeta.channelOffset)
            + static_cast<u64>(clipMeta.channelCount) * sizeof(Asset::GenaAnimationChannel);
        if (clipEnd > maxChannelByte)
        {
            maxChannelByte = static_cast<u32>(clipEnd);
        }
    }

    if (maxChannelByte > animationData.Size())
    {
        return true;
    }

    const Span<const u8> animationStrings(
        animationData.Data() + maxChannelByte,
        animationData.Size() - maxChannelByte);

    outClips.reserve(animationClipCount);
    for (const Asset::GenaAnimationClip& clipMeta : clipMetas)
    {
        if (clipMeta.channelOffset > animationData.Size())
        {
            continue;
        }

        const usize channelTableSize = static_cast<usize>(clipMeta.channelCount) * sizeof(Asset::GenaAnimationChannel);
        if ((animationData.Size() - clipMeta.channelOffset) < channelTableSize)
        {
            continue;
        }

        std::vector<Asset::GenaAnimationChannel> channels(clipMeta.channelCount);
        if (!channels.empty())
        {
            std::memcpy(
                channels.data(),
                animationData.Data() + clipMeta.channelOffset,
                channelTableSize);
        }

        std::string clipName;
        if (!ReadCStringAtOffset(animationStrings, clipMeta.nameOffset, clipName))
        {
            clipName = "Clip";
        }

        Scene::AnimationClip clip{};
        clip.assetId = clipAssetId;
        clip.name = clipName;
        clip.duration = clipMeta.durationSeconds;
        clip.loop = true;
        clip.skeleton = &outSkeleton;
        clip.skeletonAssetId = outSkeleton.assetId;
        clip.perBone.resize(outSkeleton.BoneCount());

        for (const Asset::GenaAnimationChannel& channel : channels)
        {
            if (channel.boneIndex >= clip.perBone.size())
            {
                continue;
            }

            Scene::BoneAnimation& dstBone = clip.perBone[channel.boneIndex];

            if (channel.translationOffset <= animationData.Size())
            {
                const usize bytes = static_cast<usize>(channel.translationCount) * sizeof(Asset::GenaVec3Keyframe);
                if ((animationData.Size() - channel.translationOffset) >= bytes)
                {
                    dstBone.translations.reserve(channel.translationCount);
                    for (u32 i = 0; i < channel.translationCount; ++i)
                    {
                        Asset::GenaVec3Keyframe packed{};
                        std::memcpy(
                            &packed,
                            animationData.Data() + channel.translationOffset
                                + (static_cast<usize>(i) * sizeof(Asset::GenaVec3Keyframe)),
                            sizeof(Asset::GenaVec3Keyframe));

                        Scene::Vec3Keyframe key{};
                        key.time = packed.timeSeconds;
                        key.value = Vec3(packed.x, packed.y, packed.z);
                        dstBone.translations.push_back(key);
                    }
                }
            }

            if (channel.rotationOffset <= animationData.Size())
            {
                const usize bytes = static_cast<usize>(channel.rotationCount) * sizeof(Asset::GenaQuatKeyframe);
                if ((animationData.Size() - channel.rotationOffset) >= bytes)
                {
                    dstBone.rotations.reserve(channel.rotationCount);
                    for (u32 i = 0; i < channel.rotationCount; ++i)
                    {
                        Asset::GenaQuatKeyframe packed{};
                        std::memcpy(
                            &packed,
                            animationData.Data() + channel.rotationOffset
                                + (static_cast<usize>(i) * sizeof(Asset::GenaQuatKeyframe)),
                            sizeof(Asset::GenaQuatKeyframe));

                        Scene::QuatKeyframe key{};
                        key.time = packed.timeSeconds;
                        key.value = Quat(packed.x, packed.y, packed.z, packed.w).Normalized();
                        dstBone.rotations.push_back(key);
                    }
                }
            }

            if (channel.scaleOffset <= animationData.Size())
            {
                const usize bytes = static_cast<usize>(channel.scaleCount) * sizeof(Asset::GenaVec3Keyframe);
                if ((animationData.Size() - channel.scaleOffset) >= bytes)
                {
                    dstBone.scales.reserve(channel.scaleCount);
                    for (u32 i = 0; i < channel.scaleCount; ++i)
                    {
                        Asset::GenaVec3Keyframe packed{};
                        std::memcpy(
                            &packed,
                            animationData.Data() + channel.scaleOffset
                                + (static_cast<usize>(i) * sizeof(Asset::GenaVec3Keyframe)),
                            sizeof(Asset::GenaVec3Keyframe));

                        Scene::Vec3Keyframe key{};
                        key.time = packed.timeSeconds;
                        key.value = Vec3(packed.x, packed.y, packed.z);
                        dstBone.scales.push_back(key);
                    }
                }
            }
        }

        outClips.push_back(std::move(clip));
    }

    return true;
}

[[nodiscard]] bool TryParseSkeletalDataFromMeshView(
    Asset::AssetID meshAssetId,
    const Asset::GenaMeshView& mesh,
    Scene::Skeleton& outSkeleton,
    std::vector<Scene::AnimationClip>& outClips)
{
    return TryParseSkeletalDataFromPackedSections(
        meshAssetId,
        mesh.skeletonBoneCount,
        mesh.skeletonData,
        mesh.animationClipCount,
        mesh.animationData,
        outSkeleton,
        outClips);
}

[[nodiscard]] bool TryParseSkeletalDataFromAnimationView(
    Asset::AssetID animationAssetId,
    const Asset::GenaAnimationView& animation,
    Scene::Skeleton& outSkeleton,
    std::vector<Scene::AnimationClip>& outClips)
{
    return TryParseSkeletalDataFromPackedSections(
        animationAssetId,
        animation.skeletonBoneCount,
        animation.skeletonData,
        animation.animationClipCount,
        animation.animationData,
        outSkeleton,
        outClips);
}

[[nodiscard]] bool AreSkeletonLayoutsCompatible(const Scene::Skeleton& meshSkeleton,
                                                const Scene::Skeleton& animationSkeleton)
{
    return meshSkeleton.IsLayoutCompatible(animationSkeleton);
}

[[nodiscard]] static u64 BuildAssetKey(Asset::AssetID assetId);

void AppendUniqueAnimationAssetId(std::vector<Asset::AssetID>& outAssetIds, Asset::AssetID assetId)
{
    if (!assetId.IsValid())
    {
        return;
    }

    if (std::find(outAssetIds.begin(), outAssetIds.end(), assetId) != outAssetIds.end())
    {
        return;
    }

    outAssetIds.push_back(assetId);
}

[[nodiscard]] Asset::AssetID ResolveOutputPoseInputPin(const Scene::NodeGraph& graph)
{
    for (const Scene::GraphNode& node : graph.nodes)
    {
        if (node.type == Scene::OutputPoseNode::kTypeName && !node.inputs.empty())
        {
            return node.inputs[0].id;
        }
    }

    return Asset::AssetID::Invalid();
}

[[nodiscard]] const Scene::StateGraphNode* ResolveConnectedStateGraphNode(const Scene::AnimatorComponent& animator,
                                                                          const Scene::NodeGraph& graph)
{
    const Asset::AssetID outputPoseInputPin = ResolveOutputPoseInputPin(graph);
    if (!outputPoseInputPin.IsValid())
    {
        return nullptr;
    }

    for (const Scene::GraphLink& link : graph.links)
    {
        if (link.inputPinId != outputPoseInputPin)
        {
            continue;
        }

        for (const Scene::GraphNode& graphNode : graph.nodes)
        {
            for (const Scene::GraphPin& outputPin : graphNode.outputs)
            {
                if (outputPin.id == link.outputPinId)
                {
                    return animator.graphAsset.FindStateGraphNode(graphNode.id);
                }
            }
        }
    }

    return nullptr;
}

[[nodiscard]] const Scene::PoseSourceNode* ResolveConnectedPoseSourceNode(const Scene::AnimatorComponent& animator,
                                                                          const Scene::NodeGraph& graph)
{
    const Asset::AssetID outputPoseInputPin = ResolveOutputPoseInputPin(graph);
    if (!outputPoseInputPin.IsValid())
    {
        return nullptr;
    }

    for (const Scene::GraphLink& link : graph.links)
    {
        if (link.inputPinId != outputPoseInputPin)
        {
            continue;
        }

        for (const Scene::GraphNode& graphNode : graph.nodes)
        {
            for (const Scene::GraphPin& outputPin : graphNode.outputs)
            {
                if (outputPin.id == link.outputPinId)
                {
                    return animator.graphAsset.FindPoseSourceNode(graphNode.id);
                }
            }
        }
    }

    return nullptr;
}

[[nodiscard]] const Scene::AnimatorStateMachine* ResolveBindingStateMachine(const Scene::AnimatorComponent& animator)
{
    if (const Scene::NodeGraph* rootGraph = animator.graphAsset.graphAsset.GetRootGraph())
    {
        if (const Scene::StateGraphNode* node = ResolveConnectedStateGraphNode(animator, *rootGraph))
        {
            return &node->stateMachine;
        }

        if (ResolveConnectedPoseSourceNode(animator, *rootGraph) != nullptr)
        {
            return nullptr;
        }
    }

    if (const Scene::StateMachineNode* node = animator.graph.GetRootStateMachineNode())
    {
        return &node->stateMachine;
    }

    if (animator.graph.GetRootClipNode() != nullptr)
    {
        return nullptr;
    }

    return &animator.stateMachine;
}

void CollectBlendTreeReferencedAnimationAssetIds(const Scene::AnimatorBlendTree& blendTree,
                                                 std::vector<Asset::AssetID>& outAssetIds)
{
    AppendUniqueAnimationAssetId(outAssetIds, blendTree.clipAssetId);
    for (const Scene::AnimatorBlendTree1DPoint& point : blendTree.points1D)
    {
        AppendUniqueAnimationAssetId(outAssetIds, point.animationAssetId);
    }
    for (const Scene::AnimatorBlendTree2DPoint& point : blendTree.points2D)
    {
        AppendUniqueAnimationAssetId(outAssetIds, point.animationAssetId);
    }
}

void CollectAnimatorReferencedAnimationAssetIds(const Scene::AnimatorComponent& animator,
                                                std::vector<Asset::AssetID>& outAssetIds)
{
    const Scene::AnimatorStateMachine* stateMachine = ResolveBindingStateMachine(animator);
    if (stateMachine != nullptr)
    {
        for (const Scene::AnimatorState& state : stateMachine->states)
        {
            CollectBlendTreeReferencedAnimationAssetIds(state.blendTree, outAssetIds);
        }
    }

    for (const Scene::PoseSourceNode& poseSourceNode : animator.graphAsset.poseSourceNodes)
    {
        CollectBlendTreeReferencedAnimationAssetIds(poseSourceNode.blendTree, outAssetIds);
    }
}

[[nodiscard]] const CachedAnimationView* GetOrLoadCachedAnimationAsset(
    Asset::AssetID animationAssetId,
    Asset::AssetRegistry& assetRegistry,
    Runtime::AssetManager* assetManager)
{
    if (assetManager == nullptr || !animationAssetId.IsValid())
    {
        return nullptr;
    }

    const u64 animationKey = BuildAssetKey(animationAssetId);
    const auto cacheIt = s_animationViewCache.find(animationKey);
    if (cacheIt != s_animationViewCache.end() && cacheIt->second.hasSkeletalData)
    {
        return &cacheIt->second;
    }

    const auto runtimeHandle = assetManager->GetAsset<Asset::GenaRuntimeAssetTag>(animationAssetId);
    const Asset::AssetHandleBase animationHandle = runtimeHandle.ToBase();
    if (!animationHandle.IsValid())
    {
        return nullptr;
    }

    const auto stateResult = assetRegistry.GetState(animationHandle);
    if (stateResult.IsError() || stateResult.Value() != Asset::AssetLoadState::Loaded)
    {
        return nullptr;
    }

    const auto dataResult = assetRegistry.GetBinaryData(animationHandle);
    if (dataResult.IsError())
    {
        return nullptr;
    }

    const Span<const u8> data = dataResult.Value();
    if (data.Data() == nullptr || data.Size() == 0)
    {
        return nullptr;
    }

    CachedAnimationView cached{};
    cached.ownedBytes.assign(data.Data(), data.Data() + data.Size());
    if (!TryParseAnimationViewFromOwnedBytes(cached.ownedBytes, cached.animation, cached.valid))
    {
        return nullptr;
    }

    cached.hasSkeletalData = TryParseSkeletalDataFromAnimationView(
        animationAssetId,
        cached.animation,
        cached.skeleton,
        cached.clips);
    if (cached.hasSkeletalData)
    {
        cached.skeleton.assetId = animationAssetId;
        for (Scene::AnimationClip& clip : cached.clips)
        {
            clip.skeleton = &cached.skeleton;
            clip.skeletonAssetId = cached.skeleton.assetId;
        }
    }

    s_animationViewCache.insert_or_assign(animationKey, std::move(cached));

    const auto inserted = s_animationViewCache.find(animationKey);
    if (inserted == s_animationViewCache.end() || !inserted->second.hasSkeletalData)
    {
        return nullptr;
    }

    return &inserted->second;
}

void RefreshSkeletalAnimationBindings(ECS::Registry& registry,
                                     Asset::AssetRegistry& assetRegistry,
                                     Runtime::AssetManager* assetManager)
{
    if (assetManager == nullptr)
    {
        return;
    }

    ECS::Query<ECS::Read<Scene::MeshComponent>> query(registry);
    query.ForEachWithEntity(
        [&](ECS::Entity entity, const Scene::MeshComponent& mesh)
        {
            Scene::SkeletalMeshComponent* skeletalMeshComp =
                registry.TryGetComponent<Scene::SkeletalMeshComponent>(entity);
            Scene::AnimatorComponent* animatorComp =
                registry.TryGetComponent<Scene::AnimatorComponent>(entity);
            Scene::AnimationPlayerComponent* animationPlayerComp =
                registry.TryGetComponent<Scene::AnimationPlayerComponent>(entity);

            if (skeletalMeshComp == nullptr && animatorComp == nullptr && animationPlayerComp == nullptr)
            {
                return;
            }

            const Scene::Skeleton* resolvedMeshSkeleton = nullptr;
            const std::vector<Scene::AnimationClip>* resolvedClips = nullptr;

            const CachedMeshView* cachedSkeletalAsset = nullptr;
            if (mesh.meshAssetId.IsValid())
            {
                const u64 meshKey = BuildAssetKey(mesh.meshAssetId);
                const auto cachedMeshView = s_meshViewCache.find(meshKey);
                if (cachedMeshView != s_meshViewCache.end() && cachedMeshView->second.hasSkeletalData)
                {
                    cachedSkeletalAsset = &cachedMeshView->second;
                }
                else
                {
                    const auto runtimeHandle = assetManager->GetAsset<Asset::GenaRuntimeAssetTag>(mesh.meshAssetId);
                    const Asset::AssetHandleBase handle = runtimeHandle.ToBase();
                    if (handle.IsValid())
                    {
                        const auto stateResult = assetRegistry.GetState(handle);
                        if (stateResult.IsOk() && stateResult.Value() == Asset::AssetLoadState::Loaded)
                        {
                            const auto dataResult = assetRegistry.GetBinaryData(handle);
                            if (dataResult.IsOk())
                            {
                                const Span<const u8> data = dataResult.Value();
                                if (data.Data() != nullptr && data.Size() > 0)
                                {
                                    CachedMeshView cached{};
                                    cached.ownedBytes.assign(data.Data(), data.Data() + data.Size());
                                    if (TryParseMeshViewFromOwnedBytes(cached.ownedBytes, cached.mesh, cached.valid))
                                    {
                                        cached.hasSkeletalData = TryParseSkeletalDataFromMeshView(
                                            mesh.meshAssetId,
                                            cached.mesh,
                                            cached.skeleton,
                                            cached.clips);
                                        if (cached.hasSkeletalData)
                                        {
                                            cached.skeleton.assetId = mesh.meshAssetId;
                                            for (Scene::AnimationClip& clip : cached.clips)
                                            {
                                                clip.skeleton = &cached.skeleton;
                                                clip.skeletonAssetId = cached.skeleton.assetId;
                                            }
                                        }
                                        s_meshViewCache.insert_or_assign(meshKey, std::move(cached));

                                        const auto inserted = s_meshViewCache.find(meshKey);
                                        if (inserted != s_meshViewCache.end() && inserted->second.hasSkeletalData)
                                        {
                                            cachedSkeletalAsset = &inserted->second;
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }

            if (cachedSkeletalAsset != nullptr)
            {
                resolvedMeshSkeleton = &cachedSkeletalAsset->skeleton;
                resolvedClips = &cachedSkeletalAsset->clips;
            }

            const CachedAnimationView* cachedAnimationAsset = nullptr;
            if (animationPlayerComp != nullptr && animationPlayerComp->animationAssetId.IsValid())
            {
                cachedAnimationAsset = GetOrLoadCachedAnimationAsset(
                    animationPlayerComp->animationAssetId,
                    assetRegistry,
                    assetManager);
            }

            if (cachedAnimationAsset != nullptr)
            {
                const bool compatibleSkeletons =
                    (resolvedMeshSkeleton != nullptr)
                    && AreSkeletonLayoutsCompatible(*resolvedMeshSkeleton, cachedAnimationAsset->skeleton);
                if (compatibleSkeletons)
                {
                    // Mesh skeleton remains authoritative for skinning.
                    // Standalone animation assets only override clip source.
                    resolvedClips = &cachedAnimationAsset->clips;
                }
            }

            if (skeletalMeshComp != nullptr)
            {
                skeletalMeshComp->skeleton = resolvedMeshSkeleton;
                skeletalMeshComp->skeletonAssetId =
                    (resolvedMeshSkeleton != nullptr)
                    ? resolvedMeshSkeleton->assetId
                    : Asset::AssetID::Invalid();
            }

            if (animatorComp != nullptr)
            {
                animatorComp->clipLibrary.clear();
                std::vector<Asset::AssetID> appendedAssetIds{};
                if (resolvedClips != nullptr)
                {
                    animatorComp->clipLibrary.reserve(resolvedClips->size());
                    AppendUniqueAnimationAssetId(
                        appendedAssetIds,
                        (cachedAnimationAsset != nullptr && resolvedClips == &cachedAnimationAsset->clips)
                            ? animationPlayerComp->animationAssetId
                            : mesh.meshAssetId);
                    for (const Scene::AnimationClip& clip : *resolvedClips)
                    {
                        animatorComp->clipLibrary.push_back(&clip);
                    }
                }

                std::vector<Asset::AssetID> referencedAnimationAssets{};
                CollectAnimatorReferencedAnimationAssetIds(*animatorComp, referencedAnimationAssets);
                for (Asset::AssetID referencedAssetId : referencedAnimationAssets)
                {
                    if (std::find(appendedAssetIds.begin(), appendedAssetIds.end(), referencedAssetId)
                        != appendedAssetIds.end())
                    {
                        continue;
                    }

                    const CachedAnimationView* referencedAnimationAsset = GetOrLoadCachedAnimationAsset(
                        referencedAssetId,
                        assetRegistry,
                        assetManager);
                    if (referencedAnimationAsset == nullptr
                        || resolvedMeshSkeleton == nullptr
                        || !AreSkeletonLayoutsCompatible(*resolvedMeshSkeleton, referencedAnimationAsset->skeleton))
                    {
                        continue;
                    }

                    AppendUniqueAnimationAssetId(appendedAssetIds, referencedAssetId);
                    animatorComp->clipLibrary.reserve(
                        animatorComp->clipLibrary.size() + referencedAnimationAsset->clips.size());
                    for (const Scene::AnimationClip& clip : referencedAnimationAsset->clips)
                    {
                        animatorComp->clipLibrary.push_back(&clip);
                    }
                }
            }

            if (animationPlayerComp != nullptr)
            {
                if (animatorComp != nullptr)
                {
                    const auto clipInLibrary = [&](const Scene::AnimationClip* candidate) -> bool
                    {
                        if (candidate == nullptr)
                        {
                            return false;
                        }

                        return std::find(
                                   animatorComp->clipLibrary.begin(),
                                   animatorComp->clipLibrary.end(),
                                   candidate)
                            != animatorComp->clipLibrary.end();
                    };

                    const bool currentValid = clipInLibrary(animationPlayerComp->currentClip);
                    const bool nextValid = clipInLibrary(animationPlayerComp->nextClip);
                    if (!currentValid)
                    {
                        animationPlayerComp->currentClip = nullptr;
                    }
                    if (!nextValid)
                    {
                        animationPlayerComp->nextClip = nullptr;
                    }
                    if (!currentValid || !nextValid)
                    {
                        animationPlayerComp->blendDuration = 0.0f;
                        animationPlayerComp->blendTime = 0.0f;
                    }
                }
                else if (resolvedClips != nullptr && !resolvedClips->empty())
                {
                    i32 currentClipIndex = -1;
                    for (u32 clipIndex = 0; clipIndex < static_cast<u32>(resolvedClips->size()); ++clipIndex)
                    {
                        const Scene::AnimationClip& clip = (*resolvedClips)[clipIndex];
                        if (&clip == animationPlayerComp->currentClip)
                        {
                            currentClipIndex = static_cast<i32>(clipIndex);
                            break;
                        }
                    }

                    const i32 maxClipIndex = static_cast<i32>(resolvedClips->size() - 1u);
                    animationPlayerComp->selectedClipIndex = std::clamp(
                        animationPlayerComp->selectedClipIndex,
                        0,
                        maxClipIndex);

                    if (currentClipIndex != animationPlayerComp->selectedClipIndex)
                    {
                        animationPlayerComp->currentClip =
                            &(*resolvedClips)[static_cast<usize>(animationPlayerComp->selectedClipIndex)];
                        animationPlayerComp->nextClip = nullptr;
                        animationPlayerComp->currentTime = 0.0f;
                        animationPlayerComp->blendDuration = 0.0f;
                        animationPlayerComp->blendTime = 0.0f;
                    }
                }
                else
                {
                    animationPlayerComp->currentClip = nullptr;
                    animationPlayerComp->nextClip = nullptr;
                }
            }
        });
}

[[nodiscard]] bool IsGenesisSourceRoot(const std::filesystem::path& candidate)
{
    std::error_code ec;
    const bool hasCMake = std::filesystem::exists(candidate / "CMakeLists.txt", ec);
    if (!hasCMake)
    {
        return false;
    }

    const bool hasEngine = std::filesystem::is_directory(candidate / "Engine", ec);
    const bool hasEditor = std::filesystem::is_directory(candidate / "Editor", ec);
    return hasEngine && hasEditor;
}

[[nodiscard]] std::optional<std::filesystem::path> FindSourceRootFrom(const std::filesystem::path& start)
{
    if (start.empty())
    {
        return std::nullopt;
    }

    std::filesystem::path current = start;
    while (!current.empty())
    {
        if (IsGenesisSourceRoot(current))
        {
            return current;
        }

        const std::filesystem::path parent = current.parent_path();
        if (parent == current)
        {
            break;
        }
        current = parent;
    }

    return std::nullopt;
}

[[nodiscard]] std::optional<std::filesystem::path> GetExecutableDirectory()
{
#if defined(_WIN32)
    char pathBuffer[MAX_PATH]{};
    const DWORD length = ::GetModuleFileNameA(nullptr, pathBuffer, MAX_PATH);
    if (length == 0 || length == MAX_PATH)
    {
        return std::nullopt;
    }
    return std::filesystem::path(pathBuffer).parent_path();
#else
    return std::nullopt;
#endif
}

[[nodiscard]] std::filesystem::path ResolveProjectRoot()
{
#if defined(GENESIS_SOURCE_DIR)
    const std::filesystem::path configuredRoot(GENESIS_SOURCE_DIR);
    if (IsGenesisSourceRoot(configuredRoot))
    {
        return configuredRoot;
    }
#endif

    std::error_code ec;
    const std::filesystem::path cwd = std::filesystem::current_path(ec);
    if (!ec)
    {
        if (const auto fromCwd = FindSourceRootFrom(cwd); fromCwd.has_value())
        {
            return *fromCwd;
        }
    }

    if (const auto exeDir = GetExecutableDirectory(); exeDir.has_value())
    {
        if (const auto fromExe = FindSourceRootFrom(*exeDir); fromExe.has_value())
        {
            return *fromExe;
        }
    }

    // Compile-time source file location fallback (robust for build/bin launches).
    if (const auto fromSourceFile =
            FindSourceRootFrom(std::filesystem::path(__FILE__).parent_path());
        fromSourceFile.has_value())
    {
        return *fromSourceFile;
    }

    if (!cwd.empty())
    {
        return cwd;
    }
    return std::filesystem::path(".");
}

[[nodiscard]] std::filesystem::path BuildSceneCameraStatePath(const char* scenePath)
{
    if (scenePath == nullptr)
    {
        return std::filesystem::path();
    }

    std::filesystem::path path(scenePath);
    path += kSceneCameraStateFileSuffix;
    return path;
}

[[nodiscard]] static Asset::AssetHandleBase GetPrimitiveMeshHandle(
    const Runtime::EngineContext& ctx,
    Scene::MeshGeometryType primitiveType)
{
    switch (primitiveType)
    {
        case Scene::MeshGeometryType::Cube:     return ctx.cubeMeshHandle;
        case Scene::MeshGeometryType::Plane:    return ctx.planeMeshHandle;
        case Scene::MeshGeometryType::TerrainPatch: return ctx.terrainMeshHandle;
        case Scene::MeshGeometryType::Sphere:   return ctx.sphereMeshHandle;
        case Scene::MeshGeometryType::Cylinder: return ctx.cylinderMeshHandle;
        case Scene::MeshGeometryType::Cone:     return ctx.coneMeshHandle;
        case Scene::MeshGeometryType::Capsule:  return ctx.capsuleMeshHandle;
        case Scene::MeshGeometryType::Grid:     return ctx.gridMeshHandle;
        default:                             return Asset::AssetHandleBase::Invalid();
    }
}

[[nodiscard]] static u64 BuildMeshKey(Asset::AssetHandleBase handle)
{
    return (static_cast<u64>(handle.generation + 1) << 32ull) | static_cast<u64>(handle.index + 1);
}

[[nodiscard]] static Asset::AssetHandleBase ResolveTerrainChunkRenderMeshWithOverride(
    const Scene::TerrainChunk& chunk,
    i32 forcedLod,
    u32* outResolvedLod)
{
    u32 startLod = std::min(chunk.currentLOD, Scene::TerrainComponent::MaxLODLevels - 1u);
    if (forcedLod >= 0)
    {
        startLod = std::min(static_cast<u32>(forcedLod), Scene::TerrainComponent::MaxLODLevels - 1u);
    }

    for (i32 lodIndex = static_cast<i32>(startLod); lodIndex >= 0; --lodIndex)
    {
        const Asset::AssetHandleBase candidate = chunk.lodMeshes[static_cast<usize>(lodIndex)];
        if (candidate.IsValid())
        {
            if (outResolvedLod != nullptr)
            {
                *outResolvedLod = static_cast<u32>(lodIndex);
            }
            return candidate;
        }
    }

    if (outResolvedLod != nullptr)
    {
        *outResolvedLod = 0u;
    }

    return Asset::AssetHandleBase::Invalid();
}

[[nodiscard]] static Asset::AssetHandleBase ResolveTerrainChunkSharedIndexWithLod(
    const Scene::TerrainChunk& chunk,
    u32 resolvedLod)
{
    const u32 clampedLod = std::min(resolvedLod, Scene::TerrainComponent::MaxLODLevels - 1u);
    for (i32 lodIndex = static_cast<i32>(clampedLod); lodIndex >= 0; --lodIndex)
    {
        const Asset::AssetHandleBase candidate = chunk.lodSharedIndexBuffers[static_cast<usize>(lodIndex)];
        if (candidate.IsValid())
        {
            return candidate;
        }
    }

    return Asset::AssetHandleBase::Invalid();
}

[[nodiscard]] static u64 BuildAssetKey(Asset::AssetID assetId)
{
    return assetId.high ^ (assetId.low + 0x9e3779b97f4a7c15ull + (assetId.high << 6ull) + (assetId.high >> 2ull));
}

[[nodiscard]] static u64 HashCombine(u64 seed, u64 value)
{
    return seed ^ (value + 0x9e3779b97f4a7c15ull + (seed << 6ull) + (seed >> 2ull));
}

[[nodiscard]] static u32 PackFloatBits(f32 value)
{
    u32 bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

[[nodiscard]] static u64 BuildMatrixHash(const Mat4x4& matrix)
{
    u64 hash = 0xcbf29ce484222325ull;
    for (u32 row = 0u; row < 4u; ++row)
    {
        for (u32 column = 0u; column < 4u; ++column)
        {
            hash = HashCombine(hash, static_cast<u64>(PackFloatBits(matrix[row][column])));
        }
    }
    return hash;
}

[[nodiscard]] static glm::ivec3 ComputeHismVisibilityCell(const Vec3& cameraPosition, f32 cellSize)
{
    const f32 safeCellSize = std::max(cellSize, 1.0f);
    return glm::ivec3(
        static_cast<i32>(std::floor(cameraPosition.x / safeCellSize)),
        static_cast<i32>(std::floor(cameraPosition.y / safeCellSize)),
        static_cast<i32>(std::floor(cameraPosition.z / safeCellSize)));
}

[[nodiscard]] static u64 BuildHismCullSettingsHash(const Scene::FoliageTypeRuntime& runtimeType,
                                                   bool hasCameraFrustum,
                                                   bool enableFrustumCulling,
                                                   bool hasCameraPosition)
{
    u64 key = 0xcbf29ce484222325ull;
    key = HashCombine(key, runtimeType.enabled ? 1ull : 0ull);
    key = HashCombine(key, runtimeType.castShadows ? 1ull : 0ull);
    key = HashCombine(key, static_cast<u64>(runtimeType.renderType));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(runtimeType.cullStartDistance)));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(runtimeType.cullEndDistance)));
    key = HashCombine(key, hasCameraFrustum ? 1ull : 0ull);
    key = HashCombine(key, enableFrustumCulling ? 1ull : 0ull);
    key = HashCombine(key, hasCameraPosition ? 1ull : 0ull);
    return key;
}

[[nodiscard]] static u64 BuildHismFrustumHash(const Frustum& frustum, bool hasCameraFrustum)
{
    if (!hasCameraFrustum)
    {
        return 0ull;
    }

    // Quantise frustum planes to ~0.11° normal precision and 1/16 world-unit distance precision.
    // This prevents spurious visibility-cache misses caused by floating-point noise in the VP matrix.
    static constexpr f32 kNormalQ   = 512.0f;   // 1/512 rad ≈ 0.11°
    static constexpr f32 kDistanceQ = 16.0f;    // 1/16 world unit
    u64 key = 0xcbf29ce484222325ull;
    for (u8 planeIndex = 0u; planeIndex < static_cast<u8>(FrustumPlane::Count); ++planeIndex)
    {
        const Plane& plane = frustum.planes[planeIndex];
        key = HashCombine(key, static_cast<u64>(static_cast<i64>(plane.normal.x * kNormalQ)));
        key = HashCombine(key, static_cast<u64>(static_cast<i64>(plane.normal.y * kNormalQ)));
        key = HashCombine(key, static_cast<u64>(static_cast<i64>(plane.normal.z * kNormalQ)));
        key = HashCombine(key, static_cast<u64>(static_cast<i64>(plane.distance * kDistanceQ)));
    }
    return key;
}

[[nodiscard]] static u64 BuildHismRenderStateHash(u64 meshKey,
                                                  u64 materialKey,
                                                  u32 subMeshIndex,
                                                  u32 indexOffset,
                                                  u32 indexCount,
                                                  Asset::AssetID shader,
                                                  u32 lod,
                                                  bool castShadows)
{
    u64 key = 0xcbf29ce484222325ull;
    key = HashCombine(key, meshKey);
    key = HashCombine(key, materialKey);
    key = HashCombine(key, static_cast<u64>(subMeshIndex));
    key = HashCombine(key, static_cast<u64>(indexOffset));
    key = HashCombine(key, static_cast<u64>(indexCount));
    key = HashCombine(key, BuildAssetKey(shader));
    key = HashCombine(key, static_cast<u64>(lod));
    key = HashCombine(key, castShadows ? 1ull : 0ull);
    return key;
}

static void InvalidateMeshViewCache(Asset::AssetHandleBase handle)
{
    ZoneScopedN("Editor/Terrain/InvalidateMeshViewCache");

    if (!handle.IsValid())
    {
        return;
    }

    s_meshViewCache.erase(BuildMeshKey(handle));
}

[[nodiscard]] static AABB GetMeshLocalBounds(Scene::MeshGeometryType type)
{
    switch (type)
    {
        case Scene::MeshGeometryType::Plane:
            return AABB(Vec3(-0.5f, -0.02f, -0.5f), Vec3(0.5f, 0.02f, 0.5f));
        case Scene::MeshGeometryType::TerrainPatch:
            return AABB(Vec3(0.0f, -0.02f, 0.0f), Vec3(1.0f, 0.02f, 1.0f));
        case Scene::MeshGeometryType::Sphere:
        case Scene::MeshGeometryType::Cylinder:
        case Scene::MeshGeometryType::Cone:
        case Scene::MeshGeometryType::Capsule:
        case Scene::MeshGeometryType::Cube:
            return AABB(Vec3(-0.5f, -0.5f, -0.5f), Vec3(0.5f, 0.5f, 0.5f));
        case Scene::MeshGeometryType::Grid:
            return AABB(Vec3(-0.5f, -0.02f, -0.5f), Vec3(0.5f, 0.02f, 0.5f));
        default:
            return AABB(Vec3(-0.5f, -0.5f, -0.5f), Vec3(0.5f, 0.5f, 0.5f));
    }
}

[[nodiscard]] static AABB GetTerrainChunkLocalBounds(const Scene::TerrainComponent& terrain,
                                                     const Scene::TerrainChunk& chunk)
{
    if (chunk.bounds.IsValid())
    {
        return chunk.bounds;
    }

    if (!terrain.IsValid() || terrain.heightResolution < 2u || chunk.startX >= terrain.heightResolution || chunk.startZ >= terrain.heightResolution)
    {
        return AABB{};
    }

    const u32 resolutionX = std::min(std::max(chunk.resolution, 2u), terrain.heightResolution - chunk.startX);
    const u32 resolutionZ = std::min(std::max(chunk.resolution, 2u), terrain.heightResolution - chunk.startZ);
    if (resolutionX < 2u || resolutionZ < 2u)
    {
        return AABB{};
    }

    const f32 denom = static_cast<f32>(terrain.heightResolution - 1u);
    const u32 endX = chunk.startX + resolutionX - 1u;
    const u32 endZ = chunk.startZ + resolutionZ - 1u;
    return AABB(
        Vec3(
            (static_cast<f32>(chunk.startX) / denom) * terrain.width,
            -std::max(terrain.maxHeight, 0.001f),
            (static_cast<f32>(chunk.startZ) / denom) * terrain.length),
        Vec3(
            (static_cast<f32>(endX) / denom) * terrain.width,
            std::max(terrain.maxHeight, 0.001f),
            (static_cast<f32>(endZ) / denom) * terrain.length));
}

[[nodiscard]] static AABB TransformBounds(const AABB& local, const Mat4x4& world)
{
    const Vec3 corners[8] = {
        Vec3(local.min.x, local.min.y, local.min.z),
        Vec3(local.max.x, local.min.y, local.min.z),
        Vec3(local.min.x, local.max.y, local.min.z),
        Vec3(local.max.x, local.max.y, local.min.z),
        Vec3(local.min.x, local.min.y, local.max.z),
        Vec3(local.max.x, local.min.y, local.max.z),
        Vec3(local.min.x, local.max.y, local.max.z),
        Vec3(local.max.x, local.max.y, local.max.z),
    };

    AABB worldBounds{};
    for (u32 i = 0; i < 8; ++i)
    {
        worldBounds.Expand(world.TransformPoint(corners[i]));
    }
    return worldBounds;
}

[[nodiscard]] static bool BuildWireGridMesh(f32 gridSize,
                                            f32 gridSpacing,
                                            std::vector<Vec3>& outVertices,
                                            std::vector<u16>& outIndices)
{
    outVertices.clear();
    outIndices.clear();

    const f32 clampedSize = std::max(gridSize, 1.0f);
    const f32 clampedSpacing = std::max(gridSpacing, 0.05f);
    const f32 halfExtent = clampedSize * 0.5f;

    i32 halfCells = static_cast<i32>(std::floor(halfExtent / clampedSpacing));
    halfCells = std::max(halfCells, 1);
    halfCells = std::min(halfCells, 8000);

    const u32 lineCount = static_cast<u32>((halfCells * 2 + 1) * 2 + 4);
    const u32 vertexCount = lineCount * 2;
    if (vertexCount >= 65535u)
    {
        return false;
    }

    outVertices.reserve(vertexCount);
    outIndices.reserve(vertexCount);

    auto addLine = [&](const Vec3& a, const Vec3& b)
    {
        const u16 baseIndex = static_cast<u16>(outVertices.size());
        outVertices.push_back(a);
        outVertices.push_back(b);
        outIndices.push_back(baseIndex);
        outIndices.push_back(static_cast<u16>(baseIndex + 1u));
    };

    // Regular grid lines at fixed spacing.
    for (i32 i = -halfCells; i <= halfCells; ++i)
    {
        const f32 axis = static_cast<f32>(i) * clampedSpacing;
        if (axis < -halfExtent || axis > halfExtent)
        {
            continue;
        }

        addLine(Vec3(axis, 0.0f, -halfExtent), Vec3(axis, 0.0f, halfExtent));
        addLine(Vec3(-halfExtent, 0.0f, axis), Vec3(halfExtent, 0.0f, axis));
    }

    // Ensure explicit border lines.
    addLine(Vec3(-halfExtent, 0.0f, -halfExtent), Vec3(halfExtent, 0.0f, -halfExtent));
    addLine(Vec3(-halfExtent, 0.0f, halfExtent), Vec3(halfExtent, 0.0f, halfExtent));
    addLine(Vec3(-halfExtent, 0.0f, -halfExtent), Vec3(-halfExtent, 0.0f, halfExtent));
    addLine(Vec3(halfExtent, 0.0f, -halfExtent), Vec3(halfExtent, 0.0f, halfExtent));

    return !outVertices.empty() && !outIndices.empty();
}

[[nodiscard]] static bool TryReadMeshIndex(const Asset::GenaMeshView& view,
                                           u32 indexOffset,
                                           u32& outVertexIndex)
{
    outVertexIndex = 0;

    if (view.indexElementSize == sizeof(u16))
    {
        const usize byteOffset = static_cast<usize>(indexOffset) * sizeof(u16);
        if (byteOffset > view.indexData.Size() || (view.indexData.Size() - byteOffset) < sizeof(u16))
        {
            return false;
        }

        u16 value = 0;
        std::memcpy(&value, view.indexData.Data() + byteOffset, sizeof(u16));
        outVertexIndex = static_cast<u32>(value);
        return true;
    }

    if (view.indexElementSize == sizeof(u32))
    {
        const usize byteOffset = static_cast<usize>(indexOffset) * sizeof(u32);
        if (byteOffset > view.indexData.Size() || (view.indexData.Size() - byteOffset) < sizeof(u32))
        {
            return false;
        }

        u32 value = 0;
        std::memcpy(&value, view.indexData.Data() + byteOffset, sizeof(u32));
        outVertexIndex = value;
        return true;
    }

    return false;
}

[[nodiscard]] static bool TryReadMeshPosition(const Asset::GenaMeshView& view,
                                              u32 vertexIndex,
                                              Vec3& outPosition)
{
    outPosition = Vec3::Zero();

    if (view.vertexStride < sizeof(float) * 3u)
    {
        return false;
    }

    const usize byteOffset = static_cast<usize>(vertexIndex) * static_cast<usize>(view.vertexStride);
    if (byteOffset > view.vertexData.Size() || (view.vertexData.Size() - byteOffset) < (sizeof(float) * 3u))
    {
        return false;
    }

    float xyz[3] = {};
    std::memcpy(xyz, view.vertexData.Data() + byteOffset, sizeof(xyz));
    outPosition = Vec3(xyz[0], xyz[1], xyz[2]);
    return true;
}

[[nodiscard]] static bool ComputeIndexRangeLocalBounds(const Asset::GenaMeshView& view,
                                                       u32 indexOffset,
                                                       u32 indexCount,
                                                       AABB& outBounds)
{
    outBounds = AABB{};

    if (indexCount == 0 || view.vertexCount == 0 || view.indexCount == 0)
    {
        return false;
    }

    if (indexOffset > view.indexCount || (view.indexCount - indexOffset) < indexCount)
    {
        return false;
    }

    for (u32 i = 0; i < indexCount; ++i)
    {
        u32 vertexIndex = 0;
        if (!TryReadMeshIndex(view, indexOffset + i, vertexIndex) || vertexIndex >= view.vertexCount)
        {
            return false;
        }

        Vec3 position{};
        if (!TryReadMeshPosition(view, vertexIndex, position))
        {
            return false;
        }

        outBounds.Expand(position);
    }

    return outBounds.IsValid();
}

[[nodiscard]] static bool ComputeEntityWorldBoundsForFocus(ECS::Entity entity,
                                                           ECS::Registry& registry,
                                                           const Asset::AssetDatabase* assetDatabase,
                                                           AABB& outWorldBounds)
{
    outWorldBounds = AABB{};

    const auto* transform = registry.TryGetComponent<Scene::TransformComponent>(entity);
    if (transform == nullptr)
    {
        return false;
    }

    const auto* mesh = registry.TryGetComponent<Scene::MeshComponent>(entity);
    if (mesh != nullptr)
    {
        if (const auto* terrain = registry.TryGetComponent<Scene::TerrainComponent>(entity))
        {
            const AABB localBounds(
                Vec3(0.0f, -std::max(terrain->maxHeight, 0.001f), 0.0f),
                Vec3(
                    std::max(terrain->width, 0.001f),
                    std::max(terrain->maxHeight, 0.001f),
                    std::max(terrain->length, 0.001f)));
            outWorldBounds = TransformBounds(localBounds, transform->worldMatrix);
            if (outWorldBounds.IsValid())
            {
                return true;
            }
        }

        if (mesh->meshAssetId.IsValid() && assetDatabase != nullptr)
        {
            if (const Asset::AssetDescriptor* descriptor = assetDatabase->FindByID(mesh->meshAssetId))
            {
                Vec3 centerOffset = Vec3::Zero();
                Vec3 halfExtents = Vec3(0.5f);
                if (TryResolveMeshBoundsFromDescriptor(*descriptor, centerOffset, halfExtents))
                {
                    const AABB localBounds = AABB::FromCenterExtents(centerOffset, Vec3::Max(halfExtents, Vec3(0.001f)));
                    outWorldBounds = TransformBounds(localBounds, transform->worldMatrix);
                    if (outWorldBounds.IsValid())
                    {
                        return true;
                    }
                }
            }
        }

        const AABB localBounds = GetMeshLocalBounds(mesh->geometryType);
        if (localBounds.IsValid())
        {
            outWorldBounds = TransformBounds(localBounds, transform->worldMatrix);
            if (outWorldBounds.IsValid())
            {
                return true;
            }
        }
    }

    const auto* collider = registry.TryGetComponent<Physics::ColliderComponent>(entity);
    if (collider != nullptr)
    {
        Vec3 halfExtents = Vec3(0.5f);
        switch (collider->type)
        {
            case Physics::ColliderType::Sphere:
                halfExtents = Vec3(Genesis::Max(collider->radius, 0.1f));
                break;
            case Physics::ColliderType::Capsule:
            {
                const f32 radius = Genesis::Max(collider->radius, 0.1f);
                const f32 halfHeight = Genesis::Max(collider->height * 0.5f, radius);
                halfExtents = Vec3(radius, halfHeight, radius);
                break;
            }
            case Physics::ColliderType::Mesh:
                halfExtents = Vec3::Max(collider->meshBoundsHalfExtents, Vec3(0.1f));
                break;
            case Physics::ColliderType::Box:
            default:
                halfExtents = Vec3::Max(collider->halfExtents, Vec3(0.1f));
                break;
        }

        const AABB localBounds = AABB::FromCenterExtents(collider->centerOffset, halfExtents);
        outWorldBounds = TransformBounds(localBounds, transform->worldMatrix);
        if (outWorldBounds.IsValid())
        {
            return true;
        }
    }

    outWorldBounds = AABB::FromCenterExtents(transform->worldMatrix.GetTranslation(), Vec3(0.5f));
    return true;
}

static void ComputeFocusViewFromBounds(const AABB& worldBounds,
                                       const Scene::Camera& camera,
                                       f32 currentYaw,
                                       f32 currentPitch,
                                       Vec3& outFocusPoint,
                                       f32& outDistance,
                                       f32& outYaw,
                                       f32& outPitch)
{
    const Vec3 extents = Vec3::Max(worldBounds.Extents(), Vec3(0.1f));
    const f32 halfVerticalFov = Genesis::Clamp(camera.fovY * 0.5f, Genesis::DegToRad(10.0f), Genesis::DegToRad(89.0f));
    const f32 halfHorizontalFov = std::atan(std::tan(halfVerticalFov) * Genesis::Max(camera.aspectRatio, 0.1f));
    const f32 limitingHalfFov = Genesis::Max(Genesis::Min(halfVerticalFov, halfHorizontalFov), Genesis::DegToRad(10.0f));
    const f32 sphereRadius = Genesis::Max(extents.Length(), 0.25f);

    outFocusPoint = worldBounds.Center();
    outFocusPoint.y += extents.y * 0.12f;
    outDistance = Genesis::Max((sphereRadius / std::tan(limitingHalfFov)) * 1.35f, sphereRadius + 0.5f);
    outDistance = Genesis::Clamp(outDistance, 1.0f, 500.0f);
    outYaw = currentYaw;

    const f32 minPitch = Genesis::DegToRad(20.0f);
    const f32 maxPitch = Genesis::DegToRad(55.0f);
    outPitch = currentPitch < minPitch ? minPitch : currentPitch;
    outPitch = Genesis::Clamp(outPitch, minPitch, maxPitch);
}

[[nodiscard]] static bool IsSubMeshVisibleInFrustum(
    const Frustum& cameraFrustum,
    bool hasCameraFrustum,
    bool enableFrustumCulling,
    const AABB& localBounds,
    const Mat4x4& model)
{
    if (!enableFrustumCulling || !hasCameraFrustum || !localBounds.IsValid())
    {
        return true;
    }

    const Vec3 centerWs = model.TransformPoint(localBounds.Center());
    const Vec3 extentsLs = localBounds.Extents();
    const Vec3 scaleWs = model.GetScale();
    const f32 maxScale = std::max(std::max(std::fabs(scaleWs.x), std::fabs(scaleWs.y)), std::fabs(scaleWs.z));

    // Conservative expansion avoids near-plane popping for rotated/non-uniform scaled meshes.
    const f32 radiusWs = std::max(extentsLs.Length() * maxScale, 0.01f) + 0.05f;
    return cameraFrustum.TestSphere(centerWs, radiusWs) != FrustumResult::Outside;
}

[[nodiscard]] static u64 BuildStressMapSubmissionLogKey(
    u32 entityIndex,
    u64 meshKey,
    u32 subMeshIndex,
    u32 materialIndex,
    u32 indexOffset,
    u32 indexCount)
{
    u64 key = static_cast<u64>(entityIndex);
    key ^= meshKey + 0x9e3779b97f4a7c15ull + (key << 6ull) + (key >> 2ull);
    key ^= static_cast<u64>(subMeshIndex) + 0x9e3779b97f4a7c15ull + (key << 6ull) + (key >> 2ull);
    key ^= static_cast<u64>(materialIndex) + 0x9e3779b97f4a7c15ull + (key << 6ull) + (key >> 2ull);
    key ^= static_cast<u64>(indexOffset) + 0x9e3779b97f4a7c15ull + (key << 6ull) + (key >> 2ull);
    key ^= static_cast<u64>(indexCount) + 0x9e3779b97f4a7c15ull + (key << 6ull) + (key >> 2ull);
    return key;
}

static void LogStressMapSubmissionOnce(
    ECS::Entity entity,
    u64 meshKey,
    u32 subMeshIndex,
    u32 materialIndex,
    u32 indexOffset,
    u32 indexCount)
{
    static std::unordered_set<u64> s_loggedSubmissions;

    const u64 logKey = BuildStressMapSubmissionLogKey(
        entity.index,
        meshKey,
        subMeshIndex,
        materialIndex,
        indexOffset,
        indexCount);
    if (!s_loggedSubmissions.emplace(logKey).second)
    {
        return;
    }

}

[[nodiscard]] bool TryRegisterTextureFromSourceAsset(
    const Asset::AssetDatabase* assetDatabase,
    const char* projectRoot,
    Asset::AssetID textureAssetId,
    Render::Renderer& renderer,
    u32& outTextureIndex)
{
    outTextureIndex = 0;

    if (assetDatabase == nullptr || projectRoot == nullptr || projectRoot[0] == '\0' || !textureAssetId.IsValid())
    {
        return false;
    }

    const Asset::AssetDescriptor* descriptor = assetDatabase->FindByID(textureAssetId);
    if (descriptor == nullptr || descriptor->sourcePath[0] == '\0')
    {
        return false;
    }

    std::filesystem::path sourcePath(descriptor->sourcePath);
    if (!sourcePath.is_absolute())
    {
        sourcePath = std::filesystem::path(projectRoot) / sourcePath;
    }

    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc* pixels = stbi_load(sourcePath.string().c_str(), &width, &height, &channels, 4);
    if (pixels == nullptr || width <= 0 || height <= 0)
    {
        if (pixels != nullptr)
        {
            stbi_image_free(pixels);
        }
        return false;
    }

    const usize pixelBytes = static_cast<usize>(width) * static_cast<usize>(height) * 4u;
    const bool uploaded = renderer.RegisterRuntimeTextureRgba8(
        Span<const u8>(reinterpret_cast<const u8*>(pixels), pixelBytes),
        static_cast<u32>(width),
        static_cast<u32>(height),
        outTextureIndex);

    stbi_image_free(pixels);
    return uploaded;
}

[[nodiscard]] static u32 CountEntities(ECS::Registry& registry)
{
    u32 count = 0;
    const auto& archetypes = registry.GetArchetypes();
    for (usize ai = 0; ai < archetypes.Size(); ++ai)
    {
        ECS::Archetype* archetype = archetypes[ai];
        const u32 chunkCount = archetype->GetChunkCount();
        for (u32 ci = 0; ci < chunkCount; ++ci)
        {
            count += archetype->GetChunk(ci).count;
        }
    }
    return count;
}

void NormalizeSlashes(std::string& path)
{
    for (char& c : path)
    {
        if (c == '\\')
        {
            c = '/';
        }
    }
}

[[nodiscard]] bool HydrateLinkedAnimatorControllers(ECS::Registry& registry,
                                                    const Asset::AssetDatabase* assetDatabase,
                                                    const char* projectRoot,
                                                    bool onlyWhenEmpty = true)
{
    if (assetDatabase == nullptr || projectRoot == nullptr || projectRoot[0] == '\0')
    {
        return true;
    }

    bool allHydrated = true;
    ECS::Query<ECS::Write<Scene::AnimatorComponent>> animatorQuery(registry);
    animatorQuery.ForEach([&](Scene::AnimatorComponent& animator)
    {
        if (!animator.controllerAssetId.IsValid())
        {
            return;
        }

        if (!Scene::HydrateAnimatorFromControllerAsset(assetDatabase,
                                                       projectRoot,
                                                       animator,
                                                       onlyWhenEmpty))
        {
            GEN_LOG_WARN(kLogCategory,
                         "[EditorApp] Failed to hydrate linked animator controller %llu:%llu",
                         static_cast<unsigned long long>(animator.controllerAssetId.high),
                         static_cast<unsigned long long>(animator.controllerAssetId.low));
            allHydrated = false;
        }
    });

    return allHydrated;
}

[[nodiscard]] bool FinalizeLoadedSceneRegistry(ECS::Registry& registry,
                                               const Asset::AssetDatabase* assetDatabase,
                                               Asset::AssetRegistry* assetRegistry,
                                               Asset::AssetLoader* assetLoader,
                                               const char* projectRoot,
                                               bool reloadLinkedAnimatorControllers)
{
    HydrateMeshCollisionMetadata(registry, assetDatabase);
    EnsureSceneSettingsEntities(registry);

    bool allHydrated = true;
    if (reloadLinkedAnimatorControllers)
    {
        allHydrated = HydrateLinkedAnimatorControllers(
            registry,
            assetDatabase,
            projectRoot,
            false);
    }

    if (assetDatabase != nullptr
        && assetRegistry != nullptr
        && projectRoot != nullptr
        && projectRoot[0] != '\0')
    {
        Scene::RefreshSkeletalAnimationBindings(
            registry,
            *assetDatabase,
            *assetRegistry,
            assetLoader,
            projectRoot);
    }

    return allHydrated;
}

[[nodiscard]] bool SaveLinkedAnimatorControllerSources(ECS::Registry& registry,
                                                       const Asset::AssetDatabase* assetDatabase,
                                                       const char* projectRoot)
{
    if (assetDatabase == nullptr || projectRoot == nullptr || projectRoot[0] == '\0')
    {
        return true;
    }

    struct ControllerSaveCandidate
    {
        Asset::AssetID controllerId = Asset::AssetID::Invalid();
        Scene::AnimatorComponent animator{};
        usize authoringScore = 0u;
    };

    auto scoreAnimatorAuthoring = [](const Scene::AnimatorComponent& animator) -> usize
    {
        usize score = 0u;

        score += animator.parameters.size() * 13u;
        score += animator.layers.size() * 11u;
        score += animator.stateMachine.states.size() * 17u;
        score += animator.stateMachine.transitions.size() * 7u;

        for (const Scene::AnimatorState& state : animator.stateMachine.states)
        {
            if (state.motionGraphId.IsValid())
            {
                score += 19u;
            }

            if (state.blendTree.clipAssetId.IsValid() || state.blendTree.clipIndex >= 0)
            {
                score += 5u;
            }

            score += state.blendTree.points1D.size() * 3u;
            score += state.blendTree.points2D.size() * 5u;
        }

        score += animator.graphAsset.graphAsset.graphs.size() * 23u;
        score += animator.graphAsset.stateGraphNodes.size() * 29u;
        score += animator.graphAsset.poseSourceNodes.size() * 17u;
        score += animator.graphAsset.outputPoseNodes.size() * 5u;

        for (const Scene::StateGraphNode& stateGraphNode : animator.graphAsset.stateGraphNodes)
        {
            score += stateGraphNode.stateMachine.states.size() * 19u;
            score += stateGraphNode.stateMachine.transitions.size() * 7u;
            for (const Scene::AnimatorState& state : stateGraphNode.stateMachine.states)
            {
                if (state.motionGraphId.IsValid())
                {
                    score += 23u;
                }

                if (state.blendTree.clipAssetId.IsValid() || state.blendTree.clipIndex >= 0)
                {
                    score += 5u;
                }

                score += state.blendTree.points1D.size() * 3u;
                score += state.blendTree.points2D.size() * 5u;
            }
        }

        for (const Scene::PoseSourceNode& poseSourceNode : animator.graphAsset.poseSourceNodes)
        {
            if (poseSourceNode.blendTree.clipAssetId.IsValid() || poseSourceNode.blendTree.clipIndex >= 0)
            {
                score += 11u;
            }

            score += poseSourceNode.blendTree.points1D.size() * 3u;
            score += poseSourceNode.blendTree.points2D.size() * 5u;
        }

        return score;
    };

    bool allSaved = true;
    std::vector<ControllerSaveCandidate> candidates{};

    ECS::Query<ECS::Read<Scene::AnimatorComponent>> animatorQuery(registry);
    animatorQuery.ForEach([&](const Scene::AnimatorComponent& animator)
    {
        if (!animator.controllerAssetId.IsValid())
        {
            return;
        }

        const usize score = scoreAnimatorAuthoring(animator);

        for (ControllerSaveCandidate& candidate : candidates)
        {
            if (candidate.controllerId != animator.controllerAssetId)
            {
                continue;
            }

            const bool candidateEmpty = Scene::IsAnimatorAuthoringEmpty(candidate.animator);
            const bool incomingEmpty = Scene::IsAnimatorAuthoringEmpty(animator);
            if (score > candidate.authoringScore
                || (candidateEmpty && !incomingEmpty && score >= candidate.authoringScore))
            {
                candidate.animator = animator;
                candidate.authoringScore = score;
            }

            return;
        }

        ControllerSaveCandidate candidate{};
        candidate.controllerId = animator.controllerAssetId;
        candidate.animator = animator;
        candidate.authoringScore = score;
        candidates.push_back(static_cast<ControllerSaveCandidate&&>(candidate));
    });

    for (ControllerSaveCandidate& candidate : candidates)
    {
        Scene::AnimatorComponent animatorToSave = candidate.animator;
        if (Scene::IsAnimatorAuthoringEmpty(animatorToSave)
            && !Scene::HydrateAnimatorFromControllerAsset(assetDatabase,
                                                          projectRoot,
                                                          animatorToSave,
                                                          false))
        {
            GEN_LOG_WARN(kLogCategory,
                         "[EditorApp] Refusing to save authoring-empty linked animator controller %llu:%llu",
                         static_cast<unsigned long long>(candidate.controllerId.high),
                         static_cast<unsigned long long>(candidate.controllerId.low));
            allSaved = false;
            continue;
        }

        char sourcePath[1024] = {};
        if (!Scene::ResolveAnimatorSourcePath(assetDatabase,
                                              projectRoot,
                                              candidate.controllerId,
                                              sourcePath,
                                              sizeof(sourcePath)))
        {
            GEN_LOG_WARN(kLogCategory,
                         "[EditorApp] Failed to resolve animator source for controller %llu:%llu",
                         static_cast<unsigned long long>(candidate.controllerId.high),
                         static_cast<unsigned long long>(candidate.controllerId.low));
            allSaved = false;
            continue;
        }

        if (!Scene::SaveAnimatorToGanimator(sourcePath, animatorToSave))
        {
            GEN_LOG_WARN(kLogCategory,
                         "[EditorApp] Failed to save animator source asset: %s",
                         sourcePath);
            allSaved = false;
            continue;
        }

        GEN_LOG_INFO(kLogCategory,
                     "[EditorApp] Saved animator source asset: %s",
                     sourcePath);
    }

    return allSaved;
}

[[nodiscard]] std::string MakePrefabSafeName(const char* rawName)
{
    std::string safe;
    if (rawName == nullptr)
    {
        return std::string("Prefab");
    }

    const usize len = std::strlen(rawName);
    safe.reserve(len);
    for (usize i = 0; i < len; ++i)
    {
        const char c = rawName[i];
        const bool isAlphaNum = (c >= 'a' && c <= 'z')
                             || (c >= 'A' && c <= 'Z')
                             || (c >= '0' && c <= '9');
        if (isAlphaNum || c == '_' || c == '-')
        {
            safe.push_back(c);
        }
        else if (c == ' ')
        {
            safe.push_back('_');
        }
    }

    if (safe.empty())
    {
        safe = "Prefab";
    }
    return safe;
}

[[nodiscard]] std::filesystem::path BuildUniquePrefabPath(
    const std::filesystem::path& directory,
    const char* baseName)
{
    const std::string safeBase = MakePrefabSafeName(baseName);
    std::filesystem::path candidate = directory / (safeBase + ".gfab");
    std::error_code ec;
    if (!std::filesystem::exists(candidate, ec))
    {
        return candidate;
    }

    for (u32 i = 1; i < 1000; ++i)
    {
        char suffix[16] = {};
        std::snprintf(suffix, sizeof(suffix), "_%03u", i);
        candidate = directory / (safeBase + suffix + ".gfab");
        ec.clear();
        if (!std::filesystem::exists(candidate, ec))
        {
            return candidate;
        }
    }

    return std::filesystem::path();
}

[[nodiscard]] bool IsEntityInSubtree(
    ECS::Registry& registry,
    ECS::Entity rootEntity,
    ECS::Entity candidate)
{
    if (!registry.IsAlive(candidate))
    {
        return false;
    }
    if (candidate == rootEntity)
    {
        return true;
    }

    const Scene::TransformComponent* transform = registry.TryGetComponent<Scene::TransformComponent>(candidate);
    while (transform != nullptr && transform->parent.IsValid() && registry.IsAlive(transform->parent))
    {
        if (transform->parent == rootEntity)
        {
            return true;
        }
        transform = registry.TryGetComponent<Scene::TransformComponent>(transform->parent);
    }

    return false;
}

void BuildDialogFilterBuffer(const char* filter, char* outBuffer, usize outBufferSize)
{
    if (outBuffer == nullptr || outBufferSize == 0)
    {
        return;
    }

    outBuffer[0] = '\0';
    if (filter == nullptr)
    {
        return;
    }

    usize wi = 0;
    for (usize i = 0; filter[i] != '\0' && wi + 1 < outBufferSize; ++i)
    {
        outBuffer[wi++] = (filter[i] == '|') ? '\0' : filter[i];
    }
    if (wi < outBufferSize)
    {
        outBuffer[wi++] = '\0';
    }
    if (wi < outBufferSize)
    {
        outBuffer[wi] = '\0';
    }
    else
    {
        outBuffer[outBufferSize - 1] = '\0';
    }
}

[[nodiscard]] bool OpenNativeOpenFileDialog(const char* title,
                                            const char* filter,
                                            bool allowMultiSelect,
                                            std::vector<std::string>& outPaths)
{
#if defined(_WIN32)
    outPaths.clear();

    // Keep large native dialog buffers on the heap to avoid stack probes in deep UI call paths.
    std::vector<char> fileBuffer(65536, '\0');
    const usize filterLen = (filter != nullptr) ? std::strlen(filter) : 0;
    std::vector<char> filterBuffer(filterLen + 2u, '\0');
    BuildDialogFilterBuffer(filter, filterBuffer.data(), filterBuffer.size());

    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = nullptr;
    ofn.lpstrFilter = filterBuffer.data();
    ofn.lpstrFile = fileBuffer.data();
    ofn.nMaxFile = static_cast<DWORD>(fileBuffer.size());
    ofn.lpstrTitle = title;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_EXPLORER;
    if (allowMultiSelect)
    {
        ofn.Flags |= OFN_ALLOWMULTISELECT;
    }

    if (!::GetOpenFileNameA(&ofn))
    {
        return false;
    }

    if (!allowMultiSelect)
    {
        std::string selected(fileBuffer.data());
        NormalizeSlashes(selected);
        outPaths.push_back(selected);
        return true;
    }

    const char* first = fileBuffer.data();
    const char* second = first + std::strlen(first) + 1;
    if (*second == '\0')
    {
        std::string selected(first);
        NormalizeSlashes(selected);
        outPaths.push_back(selected);
        return true;
    }

    const std::string directory(first);
    const char* it = second;
    while (*it != '\0')
    {
        std::string fullPath = directory;
        if (!fullPath.empty() && fullPath.back() != '/' && fullPath.back() != '\\')
        {
            fullPath.push_back('/');
        }
        fullPath += it;
        NormalizeSlashes(fullPath);
        outPaths.push_back(fullPath);
        it += std::strlen(it) + 1;
    }

    return !outPaths.empty();
#else
    (void)title;
    (void)filter;
    (void)allowMultiSelect;
    (void)outPaths;
    return false;
#endif
}

[[nodiscard]] bool OpenNativeSaveFileDialog(const char* title,
                                            const char* filter,
                                            const char* defaultExtension,
                                            std::string& outPath)
{
#if defined(_WIN32)
    outPath.clear();

    std::array<char, 4096> fileBuffer{};
    const usize filterLen = (filter != nullptr) ? std::strlen(filter) : 0;
    std::vector<char> filterBuffer(filterLen + 2u, '\0');
    BuildDialogFilterBuffer(filter, filterBuffer.data(), filterBuffer.size());

    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = nullptr;
    ofn.lpstrFilter = filterBuffer.data();
    ofn.lpstrFile = fileBuffer.data();
    ofn.nMaxFile = static_cast<DWORD>(fileBuffer.size());
    ofn.lpstrTitle = title;
    ofn.lpstrDefExt = defaultExtension;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_OVERWRITEPROMPT | OFN_EXPLORER;

    if (!::GetSaveFileNameA(&ofn))
    {
        return false;
    }

    outPath = fileBuffer.data();
    NormalizeSlashes(outPath);
    return !outPath.empty();
#else
    (void)title;
    (void)filter;
    (void)defaultExtension;
    (void)outPath;
    return false;
#endif
}

void ClearRegistryEntities(ECS::Registry& registry, Core::Memory::Allocator* allocator)
{
    if (allocator == nullptr)
    {
        return;
    }

    Array<ECS::Entity> toDestroy(allocator);
    const auto& archetypes = registry.GetArchetypes();
    for (usize ai = 0; ai < archetypes.Size(); ++ai)
    {
        ECS::Archetype* archetype = archetypes[ai];
        const u32 chunkCount = archetype->GetChunkCount();
        for (u32 ci = 0; ci < chunkCount; ++ci)
        {
            const ECS::Archetype::Chunk& chunk = archetype->GetChunk(ci);
            const ECS::Entity* entities = archetype->GetEntityArray(ci);
            for (u32 row = 0; row < chunk.count; ++row)
            {
                toDestroy.PushBack(entities[row]);
            }
        }
    }

    for (usize i = 0; i < toDestroy.Size(); ++i)
    {
        registry.DestroyEntity(toDestroy[i]);
    }
}

void CopyRegistryToRegistry(ECS::Registry& src,
                            ECS::Registry& dst,
                            Core::Memory::Allocator* allocator)
{
    if (allocator == nullptr)
    {
        return;
    }

    HashMap<ECS::Entity, ECS::Entity, ECS::EntityHash> entityMap(allocator);
    Array<ECS::Entity> sourceEntities(allocator);

    const auto& archetypes = src.GetArchetypes();
    for (usize ai = 0; ai < archetypes.Size(); ++ai)
    {
        ECS::Archetype* archetype = archetypes[ai];
        const u32 chunkCount = archetype->GetChunkCount();
        for (u32 ci = 0; ci < chunkCount; ++ci)
        {
            const ECS::Archetype::Chunk& chunk = archetype->GetChunk(ci);
            const ECS::Entity* entities = archetype->GetEntityArray(ci);
            for (u32 row = 0; row < chunk.count; ++row)
            {
                ECS::Entity srcEntity = entities[row];
                if (entityMap.Find(srcEntity) != nullptr)
                {
                    continue;
                }

                ECS::Entity dstEntity = dst.CreateEntity();
                entityMap.Insert(srcEntity, dstEntity);
                sourceEntities.PushBack(srcEntity);
            }
        }
    }

    for (usize i = 0; i < sourceEntities.Size(); ++i)
    {
        ECS::Entity srcEntity = sourceEntities[i];
        ECS::Entity* dstEntity = entityMap.Find(srcEntity);
        if (dstEntity == nullptr)
        {
            continue;
        }

        if (const auto* tx = src.TryGetComponent<Scene::TransformComponent>(srcEntity))
        {
            Scene::TransformComponent out = *tx;
            out.parent = ECS::Entity::Invalid();
            out.dirty  = true;
            dst.AddComponent<Scene::TransformComponent>(*dstEntity, out);
        }
        if (const auto* active = src.TryGetComponent<Scene::ActiveComponent>(srcEntity))
        {
            dst.AddComponent<Scene::ActiveComponent>(*dstEntity, *active);
        }
        if (const auto* mesh = src.TryGetComponent<Scene::MeshComponent>(srcEntity))
        {
            dst.AddComponent<Scene::MeshComponent>(*dstEntity, *mesh);
        }
        if (const auto* terrain = src.TryGetComponent<Scene::TerrainComponent>(srcEntity))
        {
            Scene::TerrainComponent copy = *terrain;
            for (Scene::TerrainChunk& chunk : copy.chunks)
            {
                chunk.lodMeshes.fill(Asset::AssetHandleBase::Invalid());
                chunk.currentLOD = 0u;
                chunk.targetLOD = 0u;
                chunk.bounds = AABB{};
                chunk.dirty = true;
            }
            for (Scene::TerrainWeightmap& weightmap : copy.weightmaps)
            {
                weightmap.gpuTexture = Asset::AssetHandleBase::Invalid();
                weightmap.dirty = true;
                Scene::ClearWeightmapDirtyRegion(weightmap);
            }
            copy.effectiveWeightmaps.clear();
            copy.autoLayerWeightsDirty = true;
            copy.effectiveLayerWeightsDirty = true;
            copy.foliage.cells.clear();
            copy.foliage.instanceIdToIndex.clear();
            copy.foliage.dirtyCellKeys.clear();
            copy.foliage.dirtyCellSet.clear();
            copy.foliage.dirty = true;
            copy.foliage.dirtyAllBatches = true;
            copy.foliage.cellsDirty = true;
            copy.pendingChunkRebuildCount = static_cast<u32>(copy.chunks.size());
            copy.nextChunkRebuildIndex = 0u;
            dst.AddComponent<Scene::TerrainComponent>(*dstEntity, copy);
        }
        if (const auto* skelMesh = src.TryGetComponent<Scene::SkeletalMeshComponent>(srcEntity))
        {
            dst.AddComponent<Scene::SkeletalMeshComponent>(*dstEntity, *skelMesh);
        }
        if (const auto* animPlayer = src.TryGetComponent<Scene::AnimationPlayerComponent>(srcEntity))
        {
            dst.AddComponent<Scene::AnimationPlayerComponent>(*dstEntity, *animPlayer);
        }
        if (const auto* skelPose = src.TryGetComponent<Scene::SkeletalPoseComponent>(srcEntity))
        {
            dst.AddComponent<Scene::SkeletalPoseComponent>(*dstEntity, *skelPose);
        }
        if (const auto* animator = src.TryGetComponent<Scene::AnimatorComponent>(srcEntity))
        {
            Scene::AnimatorComponent copy = *animator;
            copy.parameterLookup.clear();
            copy.parameterLookupLayoutHash = 0ull;
            copy.compiledStateMachine.states.clear();
            copy.compiledStateMachine.transitions.clear();
            copy.compiledStateMachine.defaultStateIndex = 0;
            copy.compiledStateMachineLayoutHash = 0ull;
            copy.compiledLayers.clear();
            copy.clipLibrary.clear();
            copy.currentStateIndex = -1;
            copy.sourceStateIndex = -1;
            copy.targetStateIndex = -1;
            copy.stateTime = 0.0f;
            copy.transitionTime = 0.0f;
            copy.transitionDuration = 0.0f;
            copy.transitioning = false;
            copy.initialized = false;
            dst.AddComponent<Scene::AnimatorComponent>(*dstEntity, copy);
        }
        if (const auto* material = src.TryGetComponent<Scene::MaterialComponent>(srcEntity))
        {
            dst.AddComponent<Scene::MaterialComponent>(*dstEntity, *material);
        }
        if (const auto* name = src.TryGetComponent<Scene::NameComponent>(srcEntity))
        {
            dst.AddComponent<Scene::NameComponent>(*dstEntity, *name);
        }
        if (const auto* cam = src.TryGetComponent<Scene::CameraComponent>(srcEntity))
        {
            dst.AddComponent<Scene::CameraComponent>(*dstEntity, *cam);
        }
        if (const auto* light = src.TryGetComponent<Scene::DirectionalLightComponent>(srcEntity))
        {
            dst.AddComponent<Scene::DirectionalLightComponent>(*dstEntity, *light);
        }
        if (const auto* skylight = src.TryGetComponent<Scene::SkylightComponent>(srcEntity))
        {
            dst.AddComponent<Scene::SkylightComponent>(*dstEntity, *skylight);
        }
        if (const auto* skybox = src.TryGetComponent<Scene::SkyboxComponent>(srcEntity))
        {
            dst.AddComponent<Scene::SkyboxComponent>(*dstEntity, *skybox);
        }
        if (const auto* point = src.TryGetComponent<Scene::PointLightComponent>(srcEntity))
        {
            dst.AddComponent<Scene::PointLightComponent>(*dstEntity, *point);
        }
        if (const auto* spot = src.TryGetComponent<Scene::SpotLightComponent>(srcEntity))
        {
            dst.AddComponent<Scene::SpotLightComponent>(*dstEntity, *spot);
        }
        if (const auto* particleSystem = src.TryGetComponent<Scene::ParticleSystemComponent>(srcEntity))
        {
            dst.AddComponent<Scene::ParticleSystemComponent>(*dstEntity, *particleSystem);
        }
        if (const auto* renderSettings = src.TryGetComponent<Scene::RenderSettingsComponent>(srcEntity))
        {
            dst.AddComponent<Scene::RenderSettingsComponent>(*dstEntity, *renderSettings);
        }
        if (const auto* post = src.TryGetComponent<Scene::PostProcessSettingsComponent>(srcEntity))
        {
            dst.AddComponent<Scene::PostProcessSettingsComponent>(*dstEntity, *post);
        }
        if (const auto* collider = src.TryGetComponent<Physics::ColliderComponent>(srcEntity))
        {
            dst.AddComponent<Physics::ColliderComponent>(*dstEntity, *collider);
        }
        if (const auto* body = src.TryGetComponent<Physics::PhysicsBodyComponent>(srcEntity))
        {
            dst.AddComponent<Physics::PhysicsBodyComponent>(*dstEntity, *body);
        }
        if (const auto* controller = src.TryGetComponent<Gameplay::CharacterControllerComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::CharacterControllerComponent>(*dstEntity, *controller);
        }
        if (const auto* cameraFollow = src.TryGetComponent<Gameplay::CameraFollowComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::CameraFollowComponent>(*dstEntity, *cameraFollow);
        }
        if (const auto* orbitCamera = src.TryGetComponent<Gameplay::OrbitCameraComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::OrbitCameraComponent>(*dstEntity, *orbitCamera);
        }
        if (const auto* health = src.TryGetComponent<Gameplay::HealthComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::HealthComponent>(*dstEntity, *health);
        }
        if (const auto* team = src.TryGetComponent<Gameplay::TeamComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::TeamComponent>(*dstEntity, *team);
        }
        if (const auto* interactable = src.TryGetComponent<Gameplay::InteractableComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::InteractableComponent>(*dstEntity, *interactable);
        }
        if (const auto* damageOnContact = src.TryGetComponent<Gameplay::DamageOnContactComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::DamageOnContactComponent>(*dstEntity, *damageOnContact);
        }
        if (const auto* lifetime = src.TryGetComponent<Gameplay::LifetimeComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::LifetimeComponent>(*dstEntity, *lifetime);
        }
        if (const auto* gameplayTags = src.TryGetComponent<Gameplay::GameplayTagSetComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::GameplayTagSetComponent>(*dstEntity, *gameplayTags);
        }
        if (const auto* ability = src.TryGetComponent<Gameplay::AbilityComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::AbilityComponent>(*dstEntity, *ability);
        }
        if (const auto* script = src.TryGetComponent<Gameplay::ScriptComponent>(srcEntity))
        {
            Gameplay::ScriptComponent copy = *script;
            for (auto& scriptSlot : copy.scripts)
            {
                scriptSlot.chunkRef = Gameplay::ScriptComponent::kLuaNoRef;
                scriptSlot.onCreateRef = Gameplay::ScriptComponent::kLuaNoRef;
                scriptSlot.onUpdateRef = Gameplay::ScriptComponent::kLuaNoRef;
                scriptSlot.onEventRef = Gameplay::ScriptComponent::kLuaNoRef;
                scriptSlot.stateRef = Gameplay::ScriptComponent::kLuaNoRef;
                scriptSlot.loaded = false;
                scriptSlot.createdCalled = false;
                scriptSlot.lastWriteTimeToken = 0;
            }
            dst.AddComponent<Gameplay::ScriptComponent>(*dstEntity, copy);
        }
        if (const auto* vscript = src.TryGetComponent<Scene::VisualScriptComponent>(srcEntity))
        {
            dst.AddComponent<Scene::VisualScriptComponent>(*dstEntity, *vscript);
        }
    }

    for (usize i = 0; i < sourceEntities.Size(); ++i)
    {
        ECS::Entity srcEntity = sourceEntities[i];
        ECS::Entity* mappedChild = entityMap.Find(srcEntity);
        if (mappedChild == nullptr)
        {
            continue;
        }

        auto* srcTx = src.TryGetComponent<Scene::TransformComponent>(srcEntity);
        auto* dstTx = dst.TryGetComponent<Scene::TransformComponent>(*mappedChild);
        if (srcTx == nullptr || dstTx == nullptr)
        {
            continue;
        }

        if (!srcTx->parent.IsValid())
        {
            dstTx->parent = ECS::Entity::Invalid();
            continue;
        }

        if (ECS::Entity* mappedParent = entityMap.Find(srcTx->parent); mappedParent != nullptr)
        {
            dstTx->parent = *mappedParent;
        }
        else
        {
            dstTx->parent = ECS::Entity::Invalid();
        }
    }
}

void CopyEntitySubtreeToRegistry(
    ECS::Registry& src,
    ECS::Entity rootEntity,
    ECS::Registry& dst,
    Core::Memory::Allocator* allocator)
{
    if (allocator == nullptr || !src.IsAlive(rootEntity))
    {
        return;
    }

    HashMap<ECS::Entity, ECS::Entity, ECS::EntityHash> entityMap(allocator);
    Array<ECS::Entity> sourceEntities(allocator);

    const auto& archetypes = src.GetArchetypes();
    for (usize ai = 0; ai < archetypes.Size(); ++ai)
    {
        ECS::Archetype* archetype = archetypes[ai];
        const u32 chunkCount = archetype->GetChunkCount();
        for (u32 ci = 0; ci < chunkCount; ++ci)
        {
            const ECS::Archetype::Chunk& chunk = archetype->GetChunk(ci);
            const ECS::Entity* entities = archetype->GetEntityArray(ci);
            for (u32 row = 0; row < chunk.count; ++row)
            {
                const ECS::Entity srcEntity = entities[row];
                if (!IsEntityInSubtree(src, rootEntity, srcEntity))
                {
                    continue;
                }

                ECS::Entity dstEntity = dst.CreateEntity();
                entityMap.Insert(srcEntity, dstEntity);
                sourceEntities.PushBack(srcEntity);
            }
        }
    }

    for (usize i = 0; i < sourceEntities.Size(); ++i)
    {
        ECS::Entity srcEntity = sourceEntities[i];
        ECS::Entity* dstEntity = entityMap.Find(srcEntity);
        if (dstEntity == nullptr)
        {
            continue;
        }

        if (const auto* tx = src.TryGetComponent<Scene::TransformComponent>(srcEntity))
        {
            Scene::TransformComponent out = *tx;
            out.parent = ECS::Entity::Invalid();
            out.dirty  = true;
            dst.AddComponent<Scene::TransformComponent>(*dstEntity, out);
        }
        if (const auto* active = src.TryGetComponent<Scene::ActiveComponent>(srcEntity))
        {
            dst.AddComponent<Scene::ActiveComponent>(*dstEntity, *active);
        }
        if (const auto* mesh = src.TryGetComponent<Scene::MeshComponent>(srcEntity))
        {
            dst.AddComponent<Scene::MeshComponent>(*dstEntity, *mesh);
        }
        if (const auto* skelMesh = src.TryGetComponent<Scene::SkeletalMeshComponent>(srcEntity))
        {
            dst.AddComponent<Scene::SkeletalMeshComponent>(*dstEntity, *skelMesh);
        }
        if (const auto* animPlayer = src.TryGetComponent<Scene::AnimationPlayerComponent>(srcEntity))
        {
            dst.AddComponent<Scene::AnimationPlayerComponent>(*dstEntity, *animPlayer);
        }
        if (const auto* skelPose = src.TryGetComponent<Scene::SkeletalPoseComponent>(srcEntity))
        {
            dst.AddComponent<Scene::SkeletalPoseComponent>(*dstEntity, *skelPose);
        }
        if (const auto* animator = src.TryGetComponent<Scene::AnimatorComponent>(srcEntity))
        {
            Scene::AnimatorComponent copy = *animator;
            copy.parameterLookup.clear();
            copy.parameterLookupLayoutHash = 0ull;
            copy.compiledStateMachine.states.clear();
            copy.compiledStateMachine.transitions.clear();
            copy.compiledStateMachine.defaultStateIndex = 0;
            copy.compiledStateMachineLayoutHash = 0ull;
            copy.compiledLayers.clear();
            copy.clipLibrary.clear();
            copy.currentStateIndex = -1;
            copy.sourceStateIndex = -1;
            copy.targetStateIndex = -1;
            copy.stateTime = 0.0f;
            copy.transitionTime = 0.0f;
            copy.transitionDuration = 0.0f;
            copy.transitioning = false;
            copy.initialized = false;
            dst.AddComponent<Scene::AnimatorComponent>(*dstEntity, copy);
        }
        if (const auto* material = src.TryGetComponent<Scene::MaterialComponent>(srcEntity))
        {
            dst.AddComponent<Scene::MaterialComponent>(*dstEntity, *material);
        }
        if (const auto* name = src.TryGetComponent<Scene::NameComponent>(srcEntity))
        {
            dst.AddComponent<Scene::NameComponent>(*dstEntity, *name);
        }
        if (const auto* cam = src.TryGetComponent<Scene::CameraComponent>(srcEntity))
        {
            dst.AddComponent<Scene::CameraComponent>(*dstEntity, *cam);
        }
        if (const auto* light = src.TryGetComponent<Scene::DirectionalLightComponent>(srcEntity))
        {
            dst.AddComponent<Scene::DirectionalLightComponent>(*dstEntity, *light);
        }
        if (const auto* skylight = src.TryGetComponent<Scene::SkylightComponent>(srcEntity))
        {
            dst.AddComponent<Scene::SkylightComponent>(*dstEntity, *skylight);
        }
        if (const auto* skybox = src.TryGetComponent<Scene::SkyboxComponent>(srcEntity))
        {
            dst.AddComponent<Scene::SkyboxComponent>(*dstEntity, *skybox);
        }
        if (const auto* point = src.TryGetComponent<Scene::PointLightComponent>(srcEntity))
        {
            dst.AddComponent<Scene::PointLightComponent>(*dstEntity, *point);
        }
        if (const auto* spot = src.TryGetComponent<Scene::SpotLightComponent>(srcEntity))
        {
            dst.AddComponent<Scene::SpotLightComponent>(*dstEntity, *spot);
        }
        if (const auto* particleSystem = src.TryGetComponent<Scene::ParticleSystemComponent>(srcEntity))
        {
            dst.AddComponent<Scene::ParticleSystemComponent>(*dstEntity, *particleSystem);
        }
        if (const auto* renderSettings = src.TryGetComponent<Scene::RenderSettingsComponent>(srcEntity))
        {
            dst.AddComponent<Scene::RenderSettingsComponent>(*dstEntity, *renderSettings);
        }
        if (const auto* post = src.TryGetComponent<Scene::PostProcessSettingsComponent>(srcEntity))
        {
            dst.AddComponent<Scene::PostProcessSettingsComponent>(*dstEntity, *post);
        }
        if (const auto* collider = src.TryGetComponent<Physics::ColliderComponent>(srcEntity))
        {
            dst.AddComponent<Physics::ColliderComponent>(*dstEntity, *collider);
        }
        if (const auto* body = src.TryGetComponent<Physics::PhysicsBodyComponent>(srcEntity))
        {
            dst.AddComponent<Physics::PhysicsBodyComponent>(*dstEntity, *body);
        }
        if (const auto* controller = src.TryGetComponent<Gameplay::CharacterControllerComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::CharacterControllerComponent>(*dstEntity, *controller);
        }
        if (const auto* cameraFollow = src.TryGetComponent<Gameplay::CameraFollowComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::CameraFollowComponent>(*dstEntity, *cameraFollow);
        }
        if (const auto* orbitCamera = src.TryGetComponent<Gameplay::OrbitCameraComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::OrbitCameraComponent>(*dstEntity, *orbitCamera);
        }
        if (const auto* health = src.TryGetComponent<Gameplay::HealthComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::HealthComponent>(*dstEntity, *health);
        }
        if (const auto* team = src.TryGetComponent<Gameplay::TeamComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::TeamComponent>(*dstEntity, *team);
        }
        if (const auto* interactable = src.TryGetComponent<Gameplay::InteractableComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::InteractableComponent>(*dstEntity, *interactable);
        }
        if (const auto* damageOnContact = src.TryGetComponent<Gameplay::DamageOnContactComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::DamageOnContactComponent>(*dstEntity, *damageOnContact);
        }
        if (const auto* lifetime = src.TryGetComponent<Gameplay::LifetimeComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::LifetimeComponent>(*dstEntity, *lifetime);
        }
        if (const auto* gameplayTags = src.TryGetComponent<Gameplay::GameplayTagSetComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::GameplayTagSetComponent>(*dstEntity, *gameplayTags);
        }
        if (const auto* ability = src.TryGetComponent<Gameplay::AbilityComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::AbilityComponent>(*dstEntity, *ability);
        }
        if (const auto* script = src.TryGetComponent<Gameplay::ScriptComponent>(srcEntity))
        {
            Gameplay::ScriptComponent copy = *script;
            for (auto& scriptSlot : copy.scripts)
            {
                scriptSlot.chunkRef = Gameplay::ScriptComponent::kLuaNoRef;
                scriptSlot.onCreateRef = Gameplay::ScriptComponent::kLuaNoRef;
                scriptSlot.onUpdateRef = Gameplay::ScriptComponent::kLuaNoRef;
                scriptSlot.onEventRef = Gameplay::ScriptComponent::kLuaNoRef;
                scriptSlot.stateRef = Gameplay::ScriptComponent::kLuaNoRef;
                scriptSlot.loaded = false;
                scriptSlot.createdCalled = false;
                scriptSlot.lastWriteTimeToken = 0;
            }
            dst.AddComponent<Gameplay::ScriptComponent>(*dstEntity, copy);
        }
        if (const auto* vscript = src.TryGetComponent<Scene::VisualScriptComponent>(srcEntity))
        {
            dst.AddComponent<Scene::VisualScriptComponent>(*dstEntity, *vscript);
        }
    }

    for (usize i = 0; i < sourceEntities.Size(); ++i)
    {
        ECS::Entity srcEntity = sourceEntities[i];
        ECS::Entity* mappedChild = entityMap.Find(srcEntity);
        if (mappedChild == nullptr)
        {
            continue;
        }

        auto* srcTx = src.TryGetComponent<Scene::TransformComponent>(srcEntity);
        auto* dstTx = dst.TryGetComponent<Scene::TransformComponent>(*mappedChild);
        if (srcTx == nullptr || dstTx == nullptr)
        {
            continue;
        }

        if (!srcTx->parent.IsValid())
        {
            dstTx->parent = ECS::Entity::Invalid();
            continue;
        }

        if (ECS::Entity* mappedParent = entityMap.Find(srcTx->parent); mappedParent != nullptr)
        {
            dstTx->parent = *mappedParent;
        }
        else
        {
            dstTx->parent = ECS::Entity::Invalid();
        }
    }
}

[[nodiscard]] ECS::Entity CreatePrimitiveEntity(ECS::Registry& registry, Scene::MeshGeometryType type)
{
    ECS::Entity e = registry.CreateEntity();
    registry.AddComponent<Scene::TransformComponent>(e);
    registry.AddComponent<Scene::ActiveComponent>(e, Scene::ActiveComponent{});
    auto& mesh = registry.AddComponent<Scene::MeshComponent>(e);
    mesh.geometryType = type;
    registry.AddComponent<Physics::ColliderComponent>(e, BuildDefaultPrimitiveCollider(type));
    char baseName[64] = {};
    BuildDefaultEntityBaseName(e, registry, baseName, sizeof(baseName));
    AssignUniqueEntityName(e, registry, baseName);
    return e;
}

[[nodiscard]] ECS::Entity DuplicateEntity(ECS::Registry& registry, ECS::Entity srcEntity)
{
    if (!registry.IsAlive(srcEntity))
    {
        return ECS::Entity::Invalid();
    }

    ECS::Entity dstEntity = registry.CreateEntity();

    if (const auto* tx = registry.TryGetComponent<Scene::TransformComponent>(srcEntity))
    {
        Scene::TransformComponent copy = *tx;
        copy.dirty = true;
        registry.AddComponent<Scene::TransformComponent>(dstEntity, copy);
    }
    else
    {
        registry.AddComponent<Scene::TransformComponent>(dstEntity);
    }

    if (const auto* active = registry.TryGetComponent<Scene::ActiveComponent>(srcEntity))
    {
        registry.AddComponent<Scene::ActiveComponent>(dstEntity, *active);
    }

    if (const auto* mesh = registry.TryGetComponent<Scene::MeshComponent>(srcEntity))
    {
        registry.AddComponent<Scene::MeshComponent>(dstEntity, *mesh);
    }
    if (const auto* skelMesh = registry.TryGetComponent<Scene::SkeletalMeshComponent>(srcEntity))
    {
        registry.AddComponent<Scene::SkeletalMeshComponent>(dstEntity, *skelMesh);
    }
    if (const auto* animPlayer = registry.TryGetComponent<Scene::AnimationPlayerComponent>(srcEntity))
    {
        registry.AddComponent<Scene::AnimationPlayerComponent>(dstEntity, *animPlayer);
    }
    if (const auto* skelPose = registry.TryGetComponent<Scene::SkeletalPoseComponent>(srcEntity))
    {
        registry.AddComponent<Scene::SkeletalPoseComponent>(dstEntity, *skelPose);
    }
    if (const auto* material = registry.TryGetComponent<Scene::MaterialComponent>(srcEntity))
    {
        registry.AddComponent<Scene::MaterialComponent>(dstEntity, *material);
    }
    if (const auto* terrain = registry.TryGetComponent<Scene::TerrainComponent>(srcEntity))
    {
        Scene::TerrainComponent copy = *terrain;
        for (Scene::TerrainChunk& chunk : copy.chunks)
        {
            chunk.lodMeshes.fill(Asset::AssetHandleBase::Invalid());
            chunk.currentLOD = 0u;
            chunk.targetLOD = 0u;
            chunk.bounds = AABB{};
            chunk.dirty = true;
        }
        for (Scene::TerrainWeightmap& weightmap : copy.weightmaps)
        {
            weightmap.gpuTexture = Asset::AssetHandleBase::Invalid();
            weightmap.dirty = true;
            Scene::ClearWeightmapDirtyRegion(weightmap);
        }
        copy.effectiveWeightmaps.clear();
        copy.autoLayerWeightsDirty = true;
        copy.effectiveLayerWeightsDirty = true;
        copy.foliage.cells.clear();
        copy.foliage.instanceIdToIndex.clear();
        copy.foliage.dirtyCellKeys.clear();
        copy.foliage.dirtyCellSet.clear();
        copy.foliage.dirty = true;
        copy.foliage.dirtyAllBatches = true;
        copy.foliage.cellsDirty = true;
        copy.pendingChunkRebuildCount = static_cast<u32>(copy.chunks.size());
        copy.nextChunkRebuildIndex = 0u;
        registry.AddComponent<Scene::TerrainComponent>(dstEntity, copy);
    }
    if (const auto* name = registry.TryGetComponent<Scene::NameComponent>(srcEntity))
    {
        registry.AddComponent<Scene::NameComponent>(dstEntity, *name);
    }
    if (const auto* cam = registry.TryGetComponent<Scene::CameraComponent>(srcEntity))
    {
        registry.AddComponent<Scene::CameraComponent>(dstEntity, *cam);
    }
    if (const auto* light = registry.TryGetComponent<Scene::DirectionalLightComponent>(srcEntity))
    {
        registry.AddComponent<Scene::DirectionalLightComponent>(dstEntity, *light);
    }
    if (const auto* skylight = registry.TryGetComponent<Scene::SkylightComponent>(srcEntity))
    {
        registry.AddComponent<Scene::SkylightComponent>(dstEntity, *skylight);
    }
    if (const auto* skybox = registry.TryGetComponent<Scene::SkyboxComponent>(srcEntity))
    {
        registry.AddComponent<Scene::SkyboxComponent>(dstEntity, *skybox);
    }
    if (const auto* point = registry.TryGetComponent<Scene::PointLightComponent>(srcEntity))
    {
        registry.AddComponent<Scene::PointLightComponent>(dstEntity, *point);
    }
    if (const auto* spot = registry.TryGetComponent<Scene::SpotLightComponent>(srcEntity))
    {
        registry.AddComponent<Scene::SpotLightComponent>(dstEntity, *spot);
    }
    if (const auto* particleSystem = registry.TryGetComponent<Scene::ParticleSystemComponent>(srcEntity))
    {
        registry.AddComponent<Scene::ParticleSystemComponent>(dstEntity, *particleSystem);
    }
    if (const auto* collider = registry.TryGetComponent<Physics::ColliderComponent>(srcEntity))
    {
        registry.AddComponent<Physics::ColliderComponent>(dstEntity, *collider);
    }
    if (const auto* body = registry.TryGetComponent<Physics::PhysicsBodyComponent>(srcEntity))
    {
        registry.AddComponent<Physics::PhysicsBodyComponent>(dstEntity, *body);
    }
    if (const auto* controller = registry.TryGetComponent<Gameplay::CharacterControllerComponent>(srcEntity))
    {
        registry.AddComponent<Gameplay::CharacterControllerComponent>(dstEntity, *controller);
    }
    if (const auto* cameraFollow = registry.TryGetComponent<Gameplay::CameraFollowComponent>(srcEntity))
    {
        registry.AddComponent<Gameplay::CameraFollowComponent>(dstEntity, *cameraFollow);
    }
    if (const auto* orbitCamera = registry.TryGetComponent<Gameplay::OrbitCameraComponent>(srcEntity))
    {
        registry.AddComponent<Gameplay::OrbitCameraComponent>(dstEntity, *orbitCamera);
    }
    if (const auto* health = registry.TryGetComponent<Gameplay::HealthComponent>(srcEntity))
    {
        registry.AddComponent<Gameplay::HealthComponent>(dstEntity, *health);
    }
    if (const auto* team = registry.TryGetComponent<Gameplay::TeamComponent>(srcEntity))
    {
        registry.AddComponent<Gameplay::TeamComponent>(dstEntity, *team);
    }
    if (const auto* interactable = registry.TryGetComponent<Gameplay::InteractableComponent>(srcEntity))
    {
        registry.AddComponent<Gameplay::InteractableComponent>(dstEntity, *interactable);
    }
    if (const auto* damageOnContact = registry.TryGetComponent<Gameplay::DamageOnContactComponent>(srcEntity))
    {
        registry.AddComponent<Gameplay::DamageOnContactComponent>(dstEntity, *damageOnContact);
    }
    if (const auto* lifetime = registry.TryGetComponent<Gameplay::LifetimeComponent>(srcEntity))
    {
        registry.AddComponent<Gameplay::LifetimeComponent>(dstEntity, *lifetime);
    }
    if (const auto* gameplayTags = registry.TryGetComponent<Gameplay::GameplayTagSetComponent>(srcEntity))
    {
        registry.AddComponent<Gameplay::GameplayTagSetComponent>(dstEntity, *gameplayTags);
    }
    if (const auto* ability = registry.TryGetComponent<Gameplay::AbilityComponent>(srcEntity))
    {
        registry.AddComponent<Gameplay::AbilityComponent>(dstEntity, *ability);
    }
    if (const auto* script = registry.TryGetComponent<Gameplay::ScriptComponent>(srcEntity))
    {
        Gameplay::ScriptComponent copy = *script;
        for (auto& scriptSlot : copy.scripts)
        {
            scriptSlot.chunkRef = Gameplay::ScriptComponent::kLuaNoRef;
            scriptSlot.onCreateRef = Gameplay::ScriptComponent::kLuaNoRef;
            scriptSlot.onUpdateRef = Gameplay::ScriptComponent::kLuaNoRef;
            scriptSlot.onEventRef = Gameplay::ScriptComponent::kLuaNoRef;
            scriptSlot.stateRef = Gameplay::ScriptComponent::kLuaNoRef;
            scriptSlot.loaded = false;
            scriptSlot.createdCalled = false;
            scriptSlot.lastWriteTimeToken = 0;
        }
        registry.AddComponent<Gameplay::ScriptComponent>(dstEntity, copy);
    }
    if (const auto* vscript = registry.TryGetComponent<Scene::VisualScriptComponent>(srcEntity))
    {
        registry.AddComponent<Scene::VisualScriptComponent>(dstEntity, *vscript);
    }

    return dstEntity;
}

} // anonymous namespace
u32 EditorApp::ResolveMaterialTextureIndex(const Scene::MaterialComponent& material,
                                           Render::Renderer& renderer)
{
    if (!material.albedoTextureAssetId.IsValid())
    {
        return material.textureIndex;
    }

    u32 textureIndex = 0;
    if (m_materialResolver.TryResolveTextureIndex(material.albedoTextureAssetId, renderer, textureIndex))
    {
        return textureIndex;
    }

    auto trySourceFallback = [&]() -> u32
    {
        u32 fallbackTextureIndex = 0;
        if (m_assetDatabase != nullptr
            && !m_ProjectRoot.empty()
            && TryRegisterTextureFromSourceAsset(
                m_assetDatabase,
                m_cachedProjectRootStr.c_str(),
                material.albedoTextureAssetId,
                renderer,
                fallbackTextureIndex))
        {
            m_materialResolver.PrimeTextureSlot(material.albedoTextureAssetId, fallbackTextureIndex);
            return fallbackTextureIndex;
        }
        return material.textureIndex;
    };
    return trySourceFallback();
}

u32 EditorApp::ResolveEmissiveTextureIndex(const Scene::MaterialComponent& material,
                                           Render::Renderer& renderer)
{
    if (!material.emissiveTextureAssetId.IsValid())
    {
        return Genesis::kInvalidIndex;
    }

    u32 textureIndex = 0;
    if (m_materialResolver.TryResolveTextureIndex(material.emissiveTextureAssetId, renderer, textureIndex))
    {
        return textureIndex;
    }

    auto trySourceFallback = [&]() -> u32
    {
        u32 fallbackTextureIndex = 0;
        if (m_assetDatabase != nullptr
            && !m_ProjectRoot.empty()
            && TryRegisterTextureFromSourceAsset(
                m_assetDatabase,
                m_cachedProjectRootStr.c_str(),
                material.emissiveTextureAssetId,
                renderer,
                fallbackTextureIndex))
        {
            m_materialResolver.PrimeTextureSlot(material.emissiveTextureAssetId, fallbackTextureIndex);
            return fallbackTextureIndex;
        }
        return Genesis::kInvalidIndex;
    };
    return trySourceFallback();
}

// ── Initialize / Shutdown ───────────────────────────────────────────────────

bool EditorApp::Initialize(Runtime::EngineConfig& config)
{
    GEN_ASSERT(!m_initialized, "EditorApp: already initialized");

    config.windowTitle = "Genesis Editor";
    config.enableImGui = true;

    m_modules = new Runtime::ModuleManager();
    Runtime::EngineContext ctx = m_modules->Initialize(config);

    m_ctx = new Runtime::EngineContext(ctx);
    m_editorRegistry = m_ctx->registry;

    GEN_LOG_INFO(kLogCategory, "[EditorApp] Engine modules initialized");

    // Register ECS systems.
    Physics::PhysicsSystem* physicsSystem = new Physics::PhysicsSystem();
    physicsSystem->Initialize();

    Scene::TransformSystem* transformSystem = new Scene::TransformSystem();
    transformSystem->Initialize();

    Scene::AnimatorSystem* animatorSystem = new Scene::AnimatorSystem();
    animatorSystem->Initialize();
    m_animatorSystem = animatorSystem;

    Scene::AnimationSystem* animationSystem = new Scene::AnimationSystem();
    animationSystem->Initialize();
    m_animationSystem = animationSystem;

    Runtime::RenderPrepSystem* renderPrepSystem = new Runtime::RenderPrepSystem();
    renderPrepSystem->Initialize();
    m_ctx->renderPrepSystem = renderPrepSystem;

    m_ctx->scheduler->RegisterSystem(physicsSystem);
    m_ctx->scheduler->RegisterSystem(transformSystem);
    m_ctx->scheduler->RegisterSystem(animatorSystem);
    m_ctx->scheduler->RegisterSystem(animationSystem);
    m_ctx->scheduler->RegisterSystem(renderPrepSystem);
    m_ctx->scheduler->RegisterSystem(m_ctx->cameraSystem);
    m_ctx->scheduler->Build();

    m_characterControllerSystem = new Physics::CharacterControllerSystem();
    m_orbitCameraSystem = new Physics::OrbitCameraSystem();
    m_abilitySystem = new Gameplay::AbilitySystem();
    m_luaScriptSystem = new Runtime::LuaScriptSystem();
    m_animatorEventSystem = new Runtime::AnimatorEventSystem();
    m_visualScriptSystem = new Runtime::VisualScriptSystem();

    // Offscreen viewport for editor scene rendering.
    u32 fbW = m_ctx->platform->GetWindow().FramebufferWidth();
    u32 fbH = m_ctx->platform->GetWindow().FramebufferHeight();
    if (fbW > 0 && fbH > 0)
    {
        bool vpOk = m_ctx->renderer->InitializeOffscreenViewport(fbW, fbH);
        if (!vpOk)
        {
            GEN_LOG_WARN(kLogCategory, "[EditorApp] Offscreen viewport init failed");
        }
    }

    const EditorAssets::WireCubeMeshData wireCubeMesh = EditorAssets::WireCubeMesh();
    if (!m_ctx->renderer->InitializeEditorWireCubeMesh(Render::EditorWireCubeMeshDesc{
            .vertices = wireCubeMesh.vertices,
            .indices = wireCubeMesh.indices,
        }))
    {
        GEN_LOG_WARN(kLogCategory, "[EditorApp] Failed to initialize editor wire cube mesh");
    }

    const EditorAssets::WireMeshData wireSphereMesh = EditorAssets::WireSphereMesh();
    if (!m_ctx->renderer->InitializeEditorWireMesh(
            Render::EditorWirePrimitive::Sphere,
            Render::EditorWireMeshDesc{
                .vertices = wireSphereMesh.vertices,
                .indices = wireSphereMesh.indices,
            }))
    {
        GEN_LOG_WARN(kLogCategory, "[EditorApp] Failed to initialize editor wire sphere mesh");
    }

    const EditorAssets::WireMeshData wireCapsuleMesh = EditorAssets::WireCapsuleMesh();
    if (!m_ctx->renderer->InitializeEditorWireMesh(
            Render::EditorWirePrimitive::Capsule,
            Render::EditorWireMeshDesc{
                .vertices = wireCapsuleMesh.vertices,
                .indices = wireCapsuleMesh.indices,
            }))
    {
        GEN_LOG_WARN(kLogCategory, "[EditorApp] Failed to initialize editor wire capsule mesh");
    }

    const EditorAssets::WireMeshData wireCylinderMesh = EditorAssets::WireCylinderMesh();
    if (!m_ctx->renderer->InitializeEditorWireMesh(
            Render::EditorWirePrimitive::Cylinder,
            Render::EditorWireMeshDesc{
                .vertices = wireCylinderMesh.vertices,
                .indices = wireCylinderMesh.indices,
            }))
    {
        GEN_LOG_WARN(kLogCategory, "[EditorApp] Failed to initialize editor wire cylinder mesh");
    }

    const EditorAssets::WireMeshData wireConeMesh = EditorAssets::WireConeMesh();
    if (!m_ctx->renderer->InitializeEditorWireMesh(
            Render::EditorWirePrimitive::Cone,
            Render::EditorWireMeshDesc{
                .vertices = wireConeMesh.vertices,
                .indices = wireConeMesh.indices,
            }))
    {
        GEN_LOG_WARN(kLogCategory, "[EditorApp] Failed to initialize editor wire cone mesh");
    }

    const EditorAssets::WireMeshData wireHemisphereMesh = EditorAssets::WireHemisphereMesh();
    if (!m_ctx->renderer->InitializeEditorWireMesh(
            Render::EditorWirePrimitive::Hemisphere,
            Render::EditorWireMeshDesc{
                .vertices = wireHemisphereMesh.vertices,
                .indices = wireHemisphereMesh.indices,
            }))
    {
        GEN_LOG_WARN(kLogCategory, "[EditorApp] Failed to initialize editor wire hemisphere mesh");
    }

    const EditorAssets::WireMeshData wireTerrainBrushMesh = EditorAssets::WireTerrainBrushMesh();
    if (!m_ctx->renderer->InitializeEditorWireMesh(
            Render::EditorWirePrimitive::TerrainBrush,
            Render::EditorWireMeshDesc{
                .vertices = wireTerrainBrushMesh.vertices,
                .indices = wireTerrainBrushMesh.indices,
            }))
    {
        GEN_LOG_WARN(kLogCategory, "[EditorApp] Failed to initialize editor wire terrain brush mesh");
    }

    // Editor camera.
    m_camera.Initialize(*m_ctx);
    GEN_LOG_INFO(kLogCategory, "[EditorApp] Editor camera initialized");

    m_ProjectRoot = ResolveProjectRoot();
    m_cachedProjectRootStr = m_ProjectRoot.string();
    m_ProjectAssetsRoot = m_ProjectRoot / kProjectAssetsFolderName;
    m_PanelLayoutPath = m_ProjectRoot / kPanelLayoutFileName;
    m_RecentScenesPath = m_ProjectRoot / kRecentScenesFileName;
    m_EditorSettingsPath = m_ProjectRoot / kEditorSettingsFileName;

    const std::string projectRootPath = m_ProjectRoot.string();
    const std::string projectAssetsRootPath = m_ProjectAssetsRoot.string();

    GEN_LOG_INFO(kLogCategory, "[EditorApp] Project root: %s", projectRootPath.c_str());
    GEN_LOG_INFO(kLogCategory, "[EditorApp] Project assets root: %s", projectAssetsRootPath.c_str());

    if (m_ctx != nullptr && m_ctx->renderer != nullptr)
    {
        static_cast<void>(m_gizmoRenderer.Initialize(*m_ctx->renderer, m_ProjectRoot));
        static_cast<void>(m_toolbarIconManager.Initialize(*m_ctx->renderer, m_cachedProjectRootStr.c_str()));
    }

    // Ensure dedicated project asset folder exists.
    std::error_code createEc;
    static_cast<void>(std::filesystem::create_directories(m_ProjectAssetsRoot, createEc));
    if (createEc)
    {
        GEN_LOG_WARN(kLogCategory,
                     "[EditorApp] Failed to create project assets directory: %s",
                     projectAssetsRootPath.c_str());
    }

    // ── File watcher for asset hot-reload ────────────────────────────────
    m_fileWatcher = new Platform::FileWatcher(m_ctx->systemAllocator);
    if (m_fileWatcher->Initialize(StringView(projectAssetsRootPath.c_str())))
    {
        m_ctx->fileWatcher = m_fileWatcher;
        GEN_LOG_INFO(kLogCategory, "[EditorApp] File watcher initialized");
    }
    else
    {
        GEN_LOG_WARN(kLogCategory, "[EditorApp] File watcher init failed");
    }

    // Asset database (source -> Library/ mapping)
    m_assetDatabase = new Asset::AssetDatabase(m_ctx->systemAllocator);
    m_assetDatabase->Initialize();
    m_assetDatabase->ScanDirectory(StringView(projectAssetsRootPath.c_str()));
    m_ctx->assetDatabase = m_assetDatabase;
    GEN_LOG_INFO(kLogCategory, "[EditorApp] Asset database initialized (%u descriptors)",
                 m_assetDatabase->GetDescriptorCount());

    // Asset importer for auto-reimport
    if (m_ctx->assetRegistry != nullptr && m_ctx->assetLoader != nullptr)
    {
        m_assetImporter = new Asset::AssetImporter(
            m_ctx->systemAllocator,
            m_assetDatabase,
            m_ctx->assetRegistry,
            m_ctx->assetLoader);
        const std::string importerPath = (m_ProjectRoot / kImporterRelativePath).string();
        m_assetImporter->SetProjectRoot(StringView(projectRootPath.c_str()));
        m_assetImporter->SetImporterPath(StringView(importerPath.c_str()));
        m_ctx->assetImporter = m_assetImporter;
        GEN_LOG_INFO(kLogCategory, "[EditorApp] Asset importer initialized");
    }

    // Runtime asset manager: watcher + database scan + NeedsReimport checks.
    m_assetManager = new Runtime::AssetManager(m_ctx->systemAllocator);
    m_assetManager->Initialize(
        StringView(projectRootPath.c_str()),
        StringView(projectAssetsRootPath.c_str()),
        m_assetDatabase,
        m_ctx->assetRegistry,
        m_ctx->assetLoader,
        m_assetImporter,
        m_fileWatcher);
    m_materialResolver.Configure(
        m_assetDatabase,
        m_ctx->assetRegistry,
        m_ctx->assetLoader,
        m_cachedProjectRootStr.c_str());

    // ── Asset browser panel ──────────────────────────────────────────────
    m_assetBrowserPanel.Initialize(StringView(projectAssetsRootPath.c_str()), m_assetDatabase);

    // Preferences (apply default theme).
    m_preferences.ApplyTheme();
    LoadEditorSettings();
    if (m_ctx != nullptr && m_ctx->registry != nullptr)
    {
        EnsureSceneSettingsEntities(*m_ctx->registry);
    }

    if (config.startupScenePath != nullptr && config.startupScenePath[0] != '\0')
    {
        m_currentScenePath = config.startupScenePath;
        NormalizeSlashes(m_currentScenePath);
        static_cast<void>(LoadSceneCameraStateFromPath(m_currentScenePath.c_str()));
    }
    else
    {
        m_currentScenePath.clear();
    }

    if (m_ctx != nullptr && m_ctx->registry != nullptr)
    {
        const bool hasStartupScenePath =
            config.startupScenePath != nullptr && config.startupScenePath[0] != '\0';
        if (!FinalizeLoadedSceneRegistry(*m_ctx->registry,
                                         m_assetDatabase,
                                         m_ctx->assetRegistry,
                                         m_ctx->assetLoader,
                                         m_cachedProjectRootStr.c_str(),
                                         hasStartupScenePath))
        {
            GEN_LOG_WARN(kLogCategory,
                         "[EditorApp] Initial scene loaded, but one or more linked animator controllers failed to hydrate.");
        }
    }

    m_defaultSceneCameraState = CaptureEditorCameraState();
    m_hasDefaultSceneCameraState = true;

    BuildDefaultRuntimeActionMap();

    // Panel visibility preferences.
    LoadPanelLayoutPreferences();
    SetActiveToolbarTool(EditorToolbarTool::Selection);
    LoadRecentScenes();

    m_quitRequested = false;
    m_initialized   = true;
    m_frameCount    = 0;
    m_lastFbWidth   = fbW;
    m_lastFbHeight  = fbH;

    GEN_LOG_INFO(kLogCategory, "[EditorApp] Initialized successfully");
    return true;
}

void EditorApp::Shutdown()
{
    if (!m_initialized)
    {
        return;
    }

    GEN_LOG_INFO(kLogCategory, "[EditorApp] Shutting down...");

    SavePanelLayoutPreferences();
    SaveRecentScenes();
    SaveEditorSettings();

    SetPlayModeMouseCapture(false);

    EndRuntimePlaySession();

    if (m_characterControllerSystem != nullptr)
    {
        delete m_characterControllerSystem;
        m_characterControllerSystem = nullptr;
    }
    if (m_orbitCameraSystem != nullptr)
    {
        delete m_orbitCameraSystem;
        m_orbitCameraSystem = nullptr;
    }
    if (m_abilitySystem != nullptr)
    {
        delete m_abilitySystem;
        m_abilitySystem = nullptr;
    }
    if (m_luaScriptSystem != nullptr)
    {
        delete m_luaScriptSystem;
        m_luaScriptSystem = nullptr;
    }
    if (m_animatorEventSystem != nullptr)
    {
        delete m_animatorEventSystem;
        m_animatorEventSystem = nullptr;
    }
    if (m_visualScriptSystem != nullptr)
    {
        delete m_visualScriptSystem;
        m_visualScriptSystem = nullptr;
    }
    m_animatorSystem = nullptr;
    m_animationSystem = nullptr;

    // ── Clean up asset hot-reload systems ────────────────────────────────
    if (m_assetManager != nullptr)
    {
        m_assetManager->Shutdown();
        delete m_assetManager;
        m_assetManager = nullptr;
    }

    if (m_assetImporter != nullptr)
    {
        if (m_ctx != nullptr)
        {
            m_ctx->assetImporter = nullptr;
        }
        delete m_assetImporter;
        m_assetImporter = nullptr;
    }

    if (m_assetDatabase != nullptr)
    {
        if (m_ctx != nullptr)
        {
            m_ctx->assetDatabase = nullptr;
        }
        m_assetDatabase->Shutdown();
        delete m_assetDatabase;
        m_assetDatabase = nullptr;
    }

    if (m_fileWatcher != nullptr)
    {
        m_fileWatcher->Shutdown();
        if (m_ctx != nullptr)
        {
            m_ctx->fileWatcher = nullptr;
        }
        delete m_fileWatcher;
        m_fileWatcher = nullptr;
    }

    m_camera.Shutdown();

    if (m_ctx != nullptr && m_ctx->renderer != nullptr)
    {
        m_ctx->renderer->ShutdownOffscreenViewport();
    }

    if (m_modules != nullptr)
    {
        m_modules->Shutdown();
        delete m_modules;
        m_modules = nullptr;
    }

    delete m_ctx;
    m_ctx = nullptr;

    m_materialResolver.Reset();
    m_gizmoRenderer.Shutdown();
    m_toolbarIconManager.Shutdown();
    s_meshViewCache.clear();
    s_animationViewCache.clear();
    Scene::ClearSkeletalAnimationBindingCaches();
    ViewportPanel::ClearMeshViewCache();

    m_initialized = false;
    GEN_LOG_INFO(kLogCategory, "[EditorApp] Shutdown complete");
}

void EditorApp::LoadPanelLayoutPreferences()
{
    std::FILE* file = nullptr;
    const std::string path = m_PanelLayoutPath.string();
    fopen_s(&file, path.c_str(), "rb");
    if (file == nullptr)
    {
        return;
    }

    char line[128]{};
    while (std::fgets(line, static_cast<int>(sizeof(line)), file) != nullptr)
    {
        char key[64]{};
        int value = 0;
        if (std::sscanf(line, "%63[^=]=%d", key, &value) != 2)
        {
            continue;
        }

        const bool enabled = (value != 0);
        if (std::strcmp(key, "Hierarchy") == 0)                 { PanelVisible(PanelId::Hierarchy) = enabled; }
        else if (std::strcmp(key, "Inspector") == 0)            { PanelVisible(PanelId::Inspector) = enabled; }
        else if (std::strcmp(key, "Viewport") == 0)             { PanelVisible(PanelId::Viewport) = enabled; }
        else if (std::strcmp(key, "Console") == 0)              { PanelVisible(PanelId::Console) = enabled; }
        else if (std::strcmp(key, "AssetBrowser") == 0)         { PanelVisible(PanelId::AssetBrowser) = enabled; }
        else if (std::strcmp(key, "MaterialEditor") == 0)       { PanelVisible(PanelId::MaterialEditor) = enabled; }
        else if (std::strcmp(key, "AnimationSystem") == 0)      { PanelVisible(PanelId::AnimationSystem) = enabled; }
        else if (std::strcmp(key, "AnimationGraph") == 0)       { PanelVisible(PanelId::AnimationSystem) = enabled; }
        else if (std::strcmp(key, "AnimatorStateMachine") == 0) { PanelVisible(PanelId::AnimationSystem) = enabled; }
        else if (std::strcmp(key, "AnimatorBlendTree") == 0)    { PanelVisible(PanelId::AnimationSystem) = enabled; }
        else if (std::strcmp(key, "Terrain") == 0)              { PanelVisible(PanelId::Terrain) = enabled; }
        else if (std::strcmp(key, "Foliage") == 0)              { PanelVisible(PanelId::Foliage) = enabled; }
        else if (std::strcmp(key, "FlowGraph") == 0)            { PanelVisible(PanelId::FlowGraph) = enabled; }
        else if (std::strcmp(key, "RenderSettings") == 0)       { PanelVisible(PanelId::RenderSettings) = enabled; }
        else if (std::strcmp(key, "PostProcessSettings") == 0)  { PanelVisible(PanelId::PostProcessSettings) = enabled; }
        else if (std::strcmp(key, "ImportSettings") == 0)       { PanelVisible(PanelId::ImportSettings) = enabled; }
        else if (std::strcmp(key, "Profiler") == 0)             { PanelVisible(PanelId::Profiler) = enabled; }
    }

    std::fclose(file);
}

void EditorApp::SavePanelLayoutPreferences() const
{
    std::FILE* file = nullptr;
    const std::string path = m_PanelLayoutPath.string();
    fopen_s(&file, path.c_str(), "wb");
    if (file == nullptr)
    {
        return;
    }

    std::fprintf(file, "Hierarchy=%d\n", PanelVisible(PanelId::Hierarchy) ? 1 : 0);
    std::fprintf(file, "Inspector=%d\n", PanelVisible(PanelId::Inspector) ? 1 : 0);
    std::fprintf(file, "Viewport=%d\n", PanelVisible(PanelId::Viewport) ? 1 : 0);
    std::fprintf(file, "Console=%d\n", PanelVisible(PanelId::Console) ? 1 : 0);
    std::fprintf(file, "AssetBrowser=%d\n", PanelVisible(PanelId::AssetBrowser) ? 1 : 0);
    std::fprintf(file, "MaterialEditor=%d\n", PanelVisible(PanelId::MaterialEditor) ? 1 : 0);
    std::fprintf(file, "AnimationSystem=%d\n", PanelVisible(PanelId::AnimationSystem) ? 1 : 0);
    std::fprintf(file, "Terrain=%d\n", PanelVisible(PanelId::Terrain) ? 1 : 0);
    std::fprintf(file, "Foliage=%d\n", PanelVisible(PanelId::Foliage) ? 1 : 0);
    std::fprintf(file, "RenderSettings=%d\n", PanelVisible(PanelId::RenderSettings) ? 1 : 0);
    std::fprintf(file, "PostProcessSettings=%d\n", PanelVisible(PanelId::PostProcessSettings) ? 1 : 0);
    std::fprintf(file, "ImportSettings=%d\n", PanelVisible(PanelId::ImportSettings) ? 1 : 0);
    std::fprintf(file, "Profiler=%d\n", PanelVisible(PanelId::Profiler) ? 1 : 0);
    std::fprintf(file, "FlowGraph=%d\n", PanelVisible(PanelId::FlowGraph) ? 1 : 0);

    std::fclose(file);
}

void EditorApp::LoadEditorSettings()
{
    std::FILE* file = nullptr;
    const std::string path = m_EditorSettingsPath.string();
    fopen_s(&file, path.c_str(), "rb");
    if (file == nullptr)
    {
        return;
    }

    char line[256]{};
    while (std::fgets(line, static_cast<int>(sizeof(line)), file) != nullptr)
    {
        char key[96]{};
        int intValue = 0;
        float floatValue = 0.0f;

        char trailingNonWhitespace = '\0';
        const int intParseCount =
            std::sscanf(line, "%95[^=]=%d %c", key, &intValue, &trailingNonWhitespace);
        if (intParseCount == 2)
        {
            const bool enabled = (intValue != 0);

            if (std::strcmp(key, "Theme") == 0)
            {
                if (intValue >= 0 && intValue <= 2)
                {
                    m_preferences.theme = static_cast<EditorTheme>(intValue);
                }
            }
            else if (std::strcmp(key, "ShowGrid") == 0) { m_preferences.showGrid = enabled; }
            else if (std::strcmp(key, "ShowFps") == 0) { m_preferences.showFps = enabled; }
            else if (std::strcmp(key, "ShowUncappedFps") == 0) { m_preferences.showUncappedFps = enabled; }
            else if (std::strcmp(key, "ShowStats") == 0) { m_preferences.showStats = enabled; }
            else if (std::strcmp(key, "VSyncEnabled") == 0) { m_preferences.vsyncEnabled = enabled; }
            else if (std::strcmp(key, "SelectionVisualMode") == 0)
            {
                if (intValue >= 0 && intValue <= 1)
                {
                    m_preferences.selectionVisualMode = static_cast<SelectionVisualMode>(intValue);
                }
            }
            else if (std::strcmp(key, "ShowColliderOutlines") == 0) { m_preferences.showColliderOutlines = enabled; }
            else if (std::strcmp(key, "ColliderOutlinesOnlySelected") == 0) { m_preferences.colliderOutlinesOnlySelected = enabled; }
            else if (std::strcmp(key, "ShowCameraPlanes") == 0) { m_showCameraPlanes = enabled; }

            continue;
        }

        if (std::sscanf(line, "%95[^=]=%f", key, &floatValue) == 2)
        {
            if (std::strcmp(key, "CameraSpeed") == 0)
            {
                m_preferences.cameraSpeed = floatValue;
            }
            else if (std::strcmp(key, "CameraSensitivity") == 0)
            {
                m_preferences.cameraSensitivity = floatValue;
            }
            else if (std::strcmp(key, "GridSize") == 0)
            {
                m_preferences.gridSize = floatValue;
            }
            else if (std::strcmp(key, "GridSpacing") == 0)
            {
                m_preferences.gridSpacing = floatValue;
            }
            else if (std::strcmp(key, "GridColorR") == 0)
            {
                m_preferences.gridColor.x = floatValue;
            }
            else if (std::strcmp(key, "GridColorG") == 0)
            {
                m_preferences.gridColor.y = floatValue;
            }
            else if (std::strcmp(key, "GridColorB") == 0)
            {
                m_preferences.gridColor.z = floatValue;
            }
            else if (std::strcmp(key, "SelectionColorR") == 0)
            {
                m_preferences.selectionColor.x = floatValue;
            }
            else if (std::strcmp(key, "SelectionColorG") == 0)
            {
                m_preferences.selectionColor.y = floatValue;
            }
            else if (std::strcmp(key, "SelectionColorB") == 0)
            {
                m_preferences.selectionColor.z = floatValue;
            }
            else if (std::strcmp(key, "SelectionLineThickness") == 0)
            {
                m_preferences.selectionLineThickness = floatValue;
            }
            else if (std::strcmp(key, "SelectionOutlinePadding") == 0)
            {
                m_preferences.selectionOutlinePadding = floatValue;
            }
            else if (std::strcmp(key, "ColliderOutlineColorR") == 0)
            {
                m_preferences.colliderOutlineColor.x = floatValue;
            }
            else if (std::strcmp(key, "ColliderOutlineColorG") == 0)
            {
                m_preferences.colliderOutlineColor.y = floatValue;
            }
            else if (std::strcmp(key, "ColliderOutlineColorB") == 0)
            {
                m_preferences.colliderOutlineColor.z = floatValue;
            }
            else if (std::strcmp(key, "AssetBrowserThumbnailSize") == 0)
            {
                m_assetBrowserPanel.SetThumbnailSize(floatValue);
            }
        }
    }

    std::fclose(file);

    m_preferences.ApplyTheme();

    if (m_ctx != nullptr && m_ctx->renderer != nullptr)
    {
        m_ctx->renderer->SetVSyncEnabled(m_preferences.vsyncEnabled);
    }

    m_camera.SetMoveSpeed(m_preferences.cameraSpeed);
    m_camera.SetLookSensitivity(m_preferences.cameraSensitivity);

    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        return;
    }
}

EditorApp::EditorCameraState EditorApp::CaptureEditorCameraState() const
{
    EditorCameraState state{};
    state.mode = m_camera.GetMode();
    state.position = m_camera.GetCamera().position;
    state.focusPoint = m_camera.GetFocusPoint();
    state.yaw = m_camera.GetYaw();
    state.pitch = m_camera.GetPitch();
    state.orbitDistance = m_camera.GetOrbitDistance();
    return state;
}

void EditorApp::ApplyEditorCameraState(const EditorCameraState& state)
{
    m_camera.SetMode(state.mode);
    m_camera.SetFocusPoint(state.focusPoint);
    m_camera.SetOrbitDistance(state.orbitDistance);
    m_camera.SetYawPitch(state.yaw, state.pitch);

    if (state.mode == CameraMode::Orbit)
    {
        m_camera.FocusOn(state.focusPoint, state.orbitDistance, true);
    }
    else
    {
        Scene::Camera& camera = m_camera.GetCamera();
        camera.position = state.position;
    }
}

bool EditorApp::SaveSceneCameraStateToPath(const char* scenePath) const
{
    const std::filesystem::path cameraStatePath = BuildSceneCameraStatePath(scenePath);
    if (cameraStatePath.empty())
    {
        return false;
    }

    std::FILE* file = nullptr;
    const std::string path = cameraStatePath.string();
    fopen_s(&file, path.c_str(), "wb");
    if (file == nullptr)
    {
        return false;
    }

    const EditorCameraState state = CaptureEditorCameraState();
    std::fprintf(file, "CameraMode=%d\n", static_cast<int>(state.mode));
    std::fprintf(file, "CameraPosX=%.6f\n", state.position.x);
    std::fprintf(file, "CameraPosY=%.6f\n", state.position.y);
    std::fprintf(file, "CameraPosZ=%.6f\n", state.position.z);
    std::fprintf(file, "CameraYaw=%.6f\n", state.yaw);
    std::fprintf(file, "CameraPitch=%.6f\n", state.pitch);
    std::fprintf(file, "CameraFocusX=%.6f\n", state.focusPoint.x);
    std::fprintf(file, "CameraFocusY=%.6f\n", state.focusPoint.y);
    std::fprintf(file, "CameraFocusZ=%.6f\n", state.focusPoint.z);
    std::fprintf(file, "CameraOrbitDistance=%.6f\n", state.orbitDistance);

    std::fclose(file);
    return true;
}

bool EditorApp::LoadSceneCameraStateFromPath(const char* scenePath)
{
    const std::filesystem::path cameraStatePath = BuildSceneCameraStatePath(scenePath);
    if (cameraStatePath.empty())
    {
        return false;
    }

    std::FILE* file = nullptr;
    const std::string path = cameraStatePath.string();
    fopen_s(&file, path.c_str(), "rb");
    if (file == nullptr)
    {
        return false;
    }

    EditorCameraState loadedState = CaptureEditorCameraState();
    bool hasLoadedMode = false;
    bool hasLoadedPose = false;
    bool hasLoadedFocus = false;
    bool hasLoadedOrbitDistance = false;

    char line[256]{};
    while (std::fgets(line, static_cast<int>(sizeof(line)), file) != nullptr)
    {
        char key[96]{};
        int intValue = 0;
        float floatValue = 0.0f;

        char trailingNonWhitespace = '\0';
        const int intParseCount =
            std::sscanf(line, "%95[^=]=%d %c", key, &intValue, &trailingNonWhitespace);
        if (intParseCount == 2)
        {
            if (std::strcmp(key, "CameraMode") == 0)
            {
                if (intValue >= static_cast<int>(CameraMode::Fly)
                    && intValue <= static_cast<int>(CameraMode::Orbit))
                {
                    loadedState.mode = static_cast<CameraMode>(intValue);
                    hasLoadedMode = true;
                }
            }
            continue;
        }

        if (std::sscanf(line, "%95[^=]=%f", key, &floatValue) == 2)
        {
            if (std::strcmp(key, "CameraPosX") == 0)
            {
                loadedState.position.x = floatValue;
                hasLoadedPose = true;
            }
            else if (std::strcmp(key, "CameraPosY") == 0)
            {
                loadedState.position.y = floatValue;
                hasLoadedPose = true;
            }
            else if (std::strcmp(key, "CameraPosZ") == 0)
            {
                loadedState.position.z = floatValue;
                hasLoadedPose = true;
            }
            else if (std::strcmp(key, "CameraYaw") == 0)
            {
                loadedState.yaw = floatValue;
                hasLoadedPose = true;
            }
            else if (std::strcmp(key, "CameraPitch") == 0)
            {
                loadedState.pitch = floatValue;
                hasLoadedPose = true;
            }
            else if (std::strcmp(key, "CameraFocusX") == 0)
            {
                loadedState.focusPoint.x = floatValue;
                hasLoadedFocus = true;
            }
            else if (std::strcmp(key, "CameraFocusY") == 0)
            {
                loadedState.focusPoint.y = floatValue;
                hasLoadedFocus = true;
            }
            else if (std::strcmp(key, "CameraFocusZ") == 0)
            {
                loadedState.focusPoint.z = floatValue;
                hasLoadedFocus = true;
            }
            else if (std::strcmp(key, "CameraOrbitDistance") == 0)
            {
                loadedState.orbitDistance = floatValue;
                hasLoadedOrbitDistance = true;
            }
        }
    }

    std::fclose(file);

    if (!hasLoadedMode && !hasLoadedPose && !hasLoadedFocus && !hasLoadedOrbitDistance)
    {
        return false;
    }

    if (!hasLoadedMode)
    {
        loadedState.mode = m_camera.GetMode();
    }
    if (!hasLoadedFocus)
    {
        loadedState.focusPoint = m_camera.GetFocusPoint();
    }
    if (!hasLoadedOrbitDistance)
    {
        loadedState.orbitDistance = m_camera.GetOrbitDistance();
    }
    if (!hasLoadedPose)
    {
        loadedState.position = m_camera.GetCamera().position;
        loadedState.yaw = m_camera.GetYaw();
        loadedState.pitch = m_camera.GetPitch();
    }

    ApplyEditorCameraState(loadedState);
    return true;
}

void EditorApp::SaveEditorSettings() const
{
    std::FILE* file = nullptr;
    const std::string path = m_EditorSettingsPath.string();
    fopen_s(&file, path.c_str(), "wb");
    if (file == nullptr)
    {
        return;
    }

    std::fprintf(file, "Theme=%d\n", static_cast<int>(m_preferences.theme));
    std::fprintf(file, "CameraSpeed=%.6f\n", m_preferences.cameraSpeed);
    std::fprintf(file, "CameraSensitivity=%.6f\n", m_preferences.cameraSensitivity);
    std::fprintf(file, "ShowGrid=%d\n", m_preferences.showGrid ? 1 : 0);
    std::fprintf(file, "GridSize=%.6f\n", m_preferences.gridSize);
    std::fprintf(file, "GridSpacing=%.6f\n", m_preferences.gridSpacing);
    std::fprintf(file, "GridColorR=%.6f\n", m_preferences.gridColor.x);
    std::fprintf(file, "GridColorG=%.6f\n", m_preferences.gridColor.y);
    std::fprintf(file, "GridColorB=%.6f\n", m_preferences.gridColor.z);
    std::fprintf(file, "ShowFps=%d\n", m_preferences.showFps ? 1 : 0);
    std::fprintf(file, "ShowUncappedFps=%d\n", m_preferences.showUncappedFps ? 1 : 0);
    std::fprintf(file, "ShowStats=%d\n", m_preferences.showStats ? 1 : 0);
    std::fprintf(file, "VSyncEnabled=%d\n", m_preferences.vsyncEnabled ? 1 : 0);
    std::fprintf(file, "SelectionVisualMode=%d\n", static_cast<int>(m_preferences.selectionVisualMode));
    std::fprintf(file, "SelectionColorR=%.6f\n", m_preferences.selectionColor.x);
    std::fprintf(file, "SelectionColorG=%.6f\n", m_preferences.selectionColor.y);
    std::fprintf(file, "SelectionColorB=%.6f\n", m_preferences.selectionColor.z);
    std::fprintf(file, "SelectionLineThickness=%.6f\n", m_preferences.selectionLineThickness);
    std::fprintf(file, "SelectionOutlinePadding=%.6f\n", m_preferences.selectionOutlinePadding);
    std::fprintf(file, "ShowColliderOutlines=%d\n", m_preferences.showColliderOutlines ? 1 : 0);
    std::fprintf(file, "ColliderOutlinesOnlySelected=%d\n", m_preferences.colliderOutlinesOnlySelected ? 1 : 0);
    std::fprintf(file, "ColliderOutlineColorR=%.6f\n", m_preferences.colliderOutlineColor.x);
    std::fprintf(file, "ColliderOutlineColorG=%.6f\n", m_preferences.colliderOutlineColor.y);
    std::fprintf(file, "ColliderOutlineColorB=%.6f\n", m_preferences.colliderOutlineColor.z);
    std::fprintf(file, "ShowCameraPlanes=%d\n", m_showCameraPlanes ? 1 : 0);
    std::fprintf(file, "AssetBrowserThumbnailSize=%.6f\n", m_assetBrowserPanel.GetThumbnailSize());

    std::fclose(file);
}

// ── Main Loop ───────────────────────────────────────────────────────────────

void EditorApp::Run()
{
    GEN_ASSERT(m_initialized, "EditorApp: not initialized");

    GEN_LOG_INFO(kLogCategory, "[EditorApp] Entering editor loop");

    while (!m_quitRequested)
    {
        RunFrame();
    }

    GEN_LOG_INFO(kLogCategory, "[EditorApp] Exited after %llu frames", m_frameCount);
}

void EditorApp::RunFrame()
{
    GEN_ASSERT(m_ctx != nullptr, "EditorApp: context is null");
    CPU_SCOPED_TIMER("Editor Main Loop");

    Runtime::EngineContext& ctx = *m_ctx;
    Platform::Platform& platform = *ctx.platform;
    Render::Renderer& renderer   = *ctx.renderer;

    // ── Frame begin ─────────────────────────────────────────────────────
    platform.BeginFrame();
    m_gameplayWorld.SyncInput(&ctx.GetInput());

    // Honor a close request before synchronous hot-reload/import work can block the UI thread.
    if (platform.GetWindow().ShouldClose())
    {
        m_quitRequested = true;
        return;
    }

    if (ctx.frameAllocator)
    {
        ctx.frameAllocator->Swap();
    }

    if (ctx.jobSystem)
    {
        ctx.jobSystem->ResetPool();
    }

    if (ctx.assetLoader)
    {
        static_cast<void>(ctx.assetLoader->PumpCompleted());
    }

    if (m_assetManager != nullptr)
    {
        static_cast<void>(m_assetManager->Update());
    }

    // ── Asset importer: process completed reimports ─────────────────────
    if (m_assetImporter != nullptr)
    {
        const u32 completedReimports = m_assetImporter->PumpCompleted();
        if (completedReimports > 0)
        {
            m_materialResolver.InvalidateMaterialCaches();
            s_meshViewCache.clear();
            s_animationViewCache.clear();
            Scene::ClearSkeletalAnimationBindingCaches();
            ViewportPanel::ClearMeshViewCache();
        }
    }

    // ── Delta time ──────────────────────────────────────────────────────
    const f64 dt  = platform.GetTimer().DeltaTime();
    const f32 dtF = static_cast<f32>(dt);

    const bool shouldCapturePlayMouseBeforeSimulation =
        (m_state.mode == EditorMode::Play)
        && m_state.viewportFocused
        && platform.GetWindow().IsFocused();
    SetPlayModeMouseCapture(shouldCapturePlayMouseBeforeSimulation);
    m_gameplayWorld.SetMouseLookEnabled(
        (m_state.mode == EditorMode::Play)
        && (platform.GetWindow().GetMouseCaptureMode() == Platform::Window::MouseCaptureMode::Captured));

    if (ctx.registry != nullptr && ctx.assetRegistry != nullptr && m_assetDatabase != nullptr)
    {
        Scene::RefreshSkeletalAnimationBindings(
            *ctx.registry,
            *m_assetDatabase,
            *ctx.assetRegistry,
            ctx.assetLoader,
            m_cachedProjectRootStr.c_str());

        ECS::Query<ECS::Read<Scene::TerrainComponent>> terrainPresentationQuery(*ctx.registry);
        terrainPresentationQuery.ForEachWithEntity(
            [&](ECS::Entity entity, const Scene::TerrainComponent& terrain)
            {
                if (terrain.chunks.empty() && IsTerrainPatchEntity(*ctx.registry, entity))
                {
                    SyncTerrainEntityPresentation(entity);
                }
            });

        Scene::TerrainRebuildResult terrainRebuildResult{};
        Scene::TerrainSystem terrainSystem(ctx.assetRegistry, ctx.systemAllocator);
        {
            ZoneScopedN("Editor/TerrainSystemUpdate");
            const Vec3 terrainLodCameraPosition = m_camera.GetCamera().position;
            if (terrainSystem.Update(*ctx.registry, &terrainRebuildResult, &terrainLodCameraPosition))
            {
                TracyPlot(
                    "Editor/Terrain/RebuiltMeshCount",
                    static_cast<int64_t>(terrainRebuildResult.rebuiltMeshCount));
                if (terrainRebuildResult.overflowed)
                {
                    ZoneScopedN("Editor/Terrain/ClearMeshViewCacheOverflow");
                    s_meshViewCache.clear();
                }
                else
                {
                    ZoneScopedN("Editor/Terrain/InvalidateRebuiltMeshes");
                    for (u32 i = 0; i < terrainRebuildResult.rebuiltMeshCount; ++i)
                    {
                        InvalidateMeshViewCache(terrainRebuildResult.rebuiltMeshes[i]);
                        renderer.InvalidateBindlessMeshResident(BuildMeshKey(terrainRebuildResult.rebuiltMeshes[i]));
                    }
                }
            }
        }
    }

    // ── Transform updates in edit mode ──────────────────────────────────
    // In edit mode, manually evaluate transform hierarchy so parented entities
    // react exactly like runtime TransformSystem updates.
    if (m_state.mode == EditorMode::Edit && ctx.registry != nullptr)
    {
        EvaluateTransformHierarchyImmediate(*ctx.registry);

        if (m_animationSystem != nullptr && ctx.systemAllocator != nullptr)
        {
            ECS::CommandBuffer commandBuffer(ctx.systemAllocator, 1024);
            if (m_animatorSystem != nullptr)
            {
                m_animatorSystem->Update(dtF, *ctx.registry, commandBuffer);
            }
            m_animationSystem->Update(dtF, *ctx.registry, commandBuffer);
            if (!commandBuffer.IsEmpty())
            {
                commandBuffer.Playback(*ctx.registry);
            }
        }
    }

    // ── Fixed update (ECS scheduler — only in play mode) ────────────────
    if (m_state.mode == EditorMode::Play)
    {
        const f64 configuredFixedDt = (ctx.config != nullptr) ? ctx.config->fixedTimestep : (1.0 / 60.0);
        const u32 configuredMaxFixedSteps = (ctx.config != nullptr) ? ctx.config->maxFixedStepsPerFrame : 5u;
        const f64 fixedDt = (configuredFixedDt > 0.0) ? configuredFixedDt : (1.0 / 60.0);
        const u32 maxFixedSteps = (configuredMaxFixedSteps > 0u) ? configuredMaxFixedSteps : 1u;
        bool tickVariableUpdate = (m_state.simClockState == SimulationClockState::Playing);
        f32 variableUpdateDt = dtF;

        if (configuredFixedDt <= 0.0 || configuredMaxFixedSteps == 0u)
        {
            static bool s_loggedInvalidFixedStepConfig = false;
            if (!s_loggedInvalidFixedStepConfig)
            {
                GEN_LOG_WARN(
                    kLogCategory,
                    "[EditorApp] Invalid fixed-step config detected (fixedTimestep=%.6f, maxFixedStepsPerFrame=%u). Using safe defaults.",
                    configuredFixedDt,
                    configuredMaxFixedSteps);
                s_loggedInvalidFixedStepConfig = true;
            }
        }

        if (m_state.simClockState == SimulationClockState::Playing)
        {
            m_playFixedAccumulator += dt;
            u32 fixedSteps = 0;
            while (m_playFixedAccumulator >= fixedDt && fixedSteps < maxFixedSteps)
            {
                if (ctx.registry != nullptr)
                {
                    Physics::RestorePhysicsBodySimulationTransforms(*ctx.registry);
                }
                m_gameplayWorld.TickFixed(static_cast<f32>(fixedDt), &ctx.GetInput());
                if (ctx.registry != nullptr)
                {
                    Physics::AdvancePhysicsBodyInterpolationHistory(*ctx.registry);
                }
                m_playFixedAccumulator -= fixedDt;
                ++fixedSteps;
            }

            if (m_playFixedAccumulator > fixedDt * 2.0)
            {
                m_playFixedAccumulator = 0.0;
            }
        }
        else if (m_state.simClockState == SimulationClockState::Paused
                 || m_state.simClockState == SimulationClockState::Stepping)
        {
            if (m_pendingStepTicks > 0)
            {
                m_state.simClockState = SimulationClockState::Stepping;
            }

            u32 stepped = 0;
            while (m_pendingStepTicks > 0 && stepped < maxFixedSteps)
            {
                if (ctx.registry != nullptr)
                {
                    Physics::RestorePhysicsBodySimulationTransforms(*ctx.registry);
                }
                m_gameplayWorld.TickFixed(static_cast<f32>(fixedDt), &ctx.GetInput());
                if (ctx.registry != nullptr)
                {
                    Physics::AdvancePhysicsBodyInterpolationHistory(*ctx.registry);
                }
                --m_pendingStepTicks;
                ++stepped;
            }

            if (stepped > 0)
            {
                tickVariableUpdate = true;
                variableUpdateDt = static_cast<f32>(fixedDt * static_cast<f64>(stepped));
            }

            if (m_pendingStepTicks == 0)
            {
                m_state.simClockState = SimulationClockState::Paused;
            }

            // If user queued a lot of steps, keep work bounded this frame.
            m_playFixedAccumulator = 0.0;
        }

        if (ctx.registry != nullptr)
        {
            const f32 fixedAlpha = static_cast<f32>(
                (fixedDt > 0.0)
                    ? std::clamp(m_playFixedAccumulator / fixedDt, 0.0, 1.0)
                    : 0.0);
            Physics::ApplyPhysicsBodyPresentation(*ctx.registry, fixedAlpha, static_cast<f32>(fixedDt));
            EvaluateTransformHierarchyImmediate(*ctx.registry);
        }

        if (tickVariableUpdate)
        {
            m_gameplayWorld.TickUpdate(variableUpdateDt);
        }

        if (ctx.registry != nullptr)
        {
            // Scheduler executes transforms before gameplay subsystems in fixed
            // ticks. Refresh once more after gameplay updates so render camera
            // uses same-frame world transforms for character/camera writes.
            EvaluateTransformHierarchyImmediate(*ctx.registry);
        }
    }

    // ── Input contexts (UI > shortcuts > camera) ───────────────────────
    const Platform::Input& input = m_ctx->GetInput();
    const ImGuiIO& io = ImGui::GetIO();
    const bool uiWantsKeyboardForText = io.WantTextInput || ImGui::IsAnyItemActive();
    const bool shortcutChordActive =
        (input.IsPhysicalKeyDown(Platform::Key::LeftControl) || input.IsPhysicalKeyDown(Platform::Key::RightControl)) ||
        (input.IsPhysicalKeyDown(Platform::Key::LeftSuper) || input.IsPhysicalKeyDown(Platform::Key::RightSuper));
    const bool allowCameraKeyboardInput =
        m_state.viewportFocused && !uiWantsKeyboardForText && !shortcutChordActive;

    // ── Editor camera update ────────────────────────────────────────────
    m_camera.SetMoveSpeed(m_preferences.cameraSpeed);
    m_camera.SetLookSensitivity(m_preferences.cameraSensitivity);
    m_camera.Update(dtF,
                    m_state.viewportMouseOwned,
                    m_state.viewportFocused,
                    allowCameraKeyboardInput);

    Vec3 activeRenderCameraPosition = m_camera.GetCamera().position;
    Mat4x4 activeRenderCameraViewProjection = m_camera.GetCamera().GetViewProjectionMatrix();

    // ── Camera -> Renderer ──────────────────────────────────────────────
    {
        const u32 renderViewportWidth = renderer.GetViewportWidth();
        const u32 renderViewportHeight = renderer.GetViewportHeight();
        if (renderViewportWidth > 0 && renderViewportHeight > 0)
        {
            m_camera.GetCamera().SetAspectRatio(renderViewportWidth, renderViewportHeight);
        }

        const Scene::Camera* renderCamera = &m_camera.GetCamera();
        Scene::Camera runtimeCamera{};

        if (m_state.mode == EditorMode::Play && ctx.registry != nullptr)
        {
            bool foundActiveRuntimeCamera = false;
            ECS::Query<ECS::Read<Scene::CameraComponent>, ECS::Read<Scene::TransformComponent>> cameraQuery(*ctx.registry);
            cameraQuery.ForEachWithEntity([&](ECS::Entity entity,
                                              const Scene::CameraComponent& camComponent,
                                              const Scene::TransformComponent& tx)
            {
                if (foundActiveRuntimeCamera
                    || !camComponent.isActive
                    || !Scene::IsEntityActiveInHierarchy(entity, *ctx.registry))
                {
                    return;
                }

                runtimeCamera = camComponent.camera;
                if (renderViewportWidth > 0 && renderViewportHeight > 0)
                {
                    runtimeCamera.SetAspectRatio(renderViewportWidth, renderViewportHeight);
                }

                const ECS::Entity orbitEntity = FindAttachedOrbitCameraEntity(*ctx.registry, entity);
                if (!orbitEntity.IsValid())
                {
                    runtimeCamera.position = tx.worldMatrix.GetTranslation();

                    const Vec3 forward = tx.worldMatrix.TransformDirection(Vec3::Forward()).NormalizedSafe();
                    const Vec3 up = tx.worldMatrix.TransformDirection(Vec3::Up()).NormalizedSafe();
                    if (forward.LengthSquared() > kEpsilon && up.LengthSquared() > kEpsilon)
                    {
                        runtimeCamera.LookAt(runtimeCamera.position + forward, up);
                    }
                }

                renderCamera = &runtimeCamera;
                foundActiveRuntimeCamera = true;
            });
        }

        activeRenderCameraViewProjection = renderCamera->GetViewProjectionMatrix();
        renderer.SetViewProjection(activeRenderCameraViewProjection);
        renderer.SetCameraData(
            renderCamera->GetViewMatrix(),
            renderCamera->GetProjectionMatrix(),
            renderCamera->nearPlane,
            renderCamera->farPlane,
            renderCamera->position);

        activeRenderCameraPosition = renderCamera->position;
    }

    // ── Directional light -> Renderer ───────────────────────────────────
    if (ctx.registry != nullptr)
    {
        bool hasDirectionalLight = false;
        ECS::Query<ECS::Read<Scene::DirectionalLightComponent>> lightQuery(*ctx.registry);
        lightQuery.ForEachWithEntity(
            [&renderer, &hasDirectionalLight, registry = ctx.registry](
                ECS::Entity entity,
                const Scene::DirectionalLightComponent& light)
            {
                if (!Scene::IsEntityActiveInHierarchy(entity, *registry))
                {
                    return;
                }

                hasDirectionalLight = true;
                renderer.SetDirectionalLight(
                    light.direction,
                    light.color,
                    light.intensity,
                    light.castShadows,
                    light.shadowBias,
                    light.shadowNormalBias,
                    light.cascadeSplitLambda,
                    light.shadowDistance,
                    light.rtShadowMaxDistanceOverride,
                    light.dynamicShadowDistanceScaling);
            });

        if (!hasDirectionalLight)
        {
            renderer.SetDirectionalLight(
                Vec3(0.0f, -1.0f, 0.0f),
                Vec3::Zero(),
                0.0f,
                false,
                0.0f,
                0.0f,
                0.85f,
                0.0f,
                0.0f,
                false);
        }

        bool hasSkybox = false;
        Vec3 skyboxAmbientColor = Vec3(0.70f, 0.78f, 0.90f);
        f32 skyboxAmbientIntensity = 0.18f;
        ECS::Query<ECS::Read<Scene::SkyboxComponent>> skyboxQuery(*ctx.registry);
        skyboxQuery.ForEachWithEntity(
            [&renderer, &hasSkybox, &skyboxAmbientColor, &skyboxAmbientIntensity, registry = ctx.registry](
                ECS::Entity entity,
                const Scene::SkyboxComponent& skybox)
            {
                if (!Scene::IsEntityActiveInHierarchy(entity, *registry))
                {
                    return;
                }

                hasSkybox = true;
                Render::SkyboxData data{};
                data.enabled = true;
                data.mode = static_cast<Render::SkyboxMode>(static_cast<u32>(skybox.mode));
                data.gradientTopColor = skybox.gradientTopColor;
                data.gradientHorizonColor = skybox.gradientHorizonColor;
                data.gradientBottomColor = skybox.gradientBottomColor;
                data.gradientExponent = skybox.gradientExponent;
                for (u32 i = 0; i < 6; ++i)
                {
                    data.cubemapTextureIndices[i] = skybox.cubemapTextureIndices[i];
                }
                data.cubemapTint = skybox.cubemapTint;
                data.cubemapExposure = skybox.cubemapExposure;
                data.ambientColor = skybox.ambientColor;
                data.ambientIntensity = skybox.ambientIntensity;
                skyboxAmbientColor = skybox.ambientColor;
                skyboxAmbientIntensity = skybox.ambientIntensity;
                renderer.SetSkybox(data);
            });

        if (!hasSkybox)
        {
            Render::SkyboxData disabledSkybox{};
            disabledSkybox.enabled = false;
            renderer.SetSkybox(disabledSkybox);
        }

        bool hasSkylight = false;
        ECS::Query<ECS::Read<Scene::SkylightComponent>> skylightQuery(*ctx.registry);
        skylightQuery.ForEachWithEntity(
            [&renderer, &hasSkylight, registry = ctx.registry](
                ECS::Entity entity,
                const Scene::SkylightComponent& skylight)
            {
                if (!Scene::IsEntityActiveInHierarchy(entity, *registry))
                {
                    return;
                }

                hasSkylight = true;
                Render::SkylightData data{};
                data.sourceType = static_cast<Render::SkylightSourceType>(static_cast<u32>(skylight.sourceType));
                data.realTimeRecapture = skylight.realTimeRecapture;
                data.captureRevision = skylight.captureRevision;
                for (u32 i = 0; i < 6; ++i)
                {
                    data.cubemapTextureIndices[i] = skylight.specifiedCubemapTextureIndices[i];
                }
                data.color = skylight.color;
                data.intensity = skylight.intensity;
                renderer.SetSkylight(data);
            });

        if (!hasSkylight)
        {
            Render::SkylightData fallback{};
            if (hasSkybox)
            {
                fallback.color = skyboxAmbientColor;
                fallback.intensity = skyboxAmbientIntensity;
            }
            renderer.SetSkylight(fallback);
        }

        static constexpr u32 kMaxSubmittedPointLights = 32;
        static constexpr u32 kMaxSubmittedSpotLights = 32;

        struct ScoredPointLight
        {
            Render::PointLightData light{};
            f32 score = 0.0f;
        };

        struct ScoredSpotLight
        {
            Render::SpotLightData light{};
            f32 score = 0.0f;
        };

        ScoredPointLight topPoints[kMaxSubmittedPointLights]{};
        ScoredSpotLight topSpots[kMaxSubmittedSpotLights]{};
        u32 topPointCount = 0;
        u32 topSpotCount = 0;

        const Vec3 cameraPos = m_camera.GetCamera().position;

        auto insertTopPoint = [&topPoints, &topPointCount](const ScoredPointLight& candidate)
        {
            if (topPointCount < kMaxSubmittedPointLights)
            {
                topPoints[topPointCount++] = candidate;
            }
            else if (candidate.score > topPoints[topPointCount - 1].score)
            {
                topPoints[topPointCount - 1] = candidate;
            }
            else
            {
                return;
            }

            for (u32 i = topPointCount - 1; i > 0; --i)
            {
                if (topPoints[i].score <= topPoints[i - 1].score)
                {
                    break;
                }
                std::swap(topPoints[i], topPoints[i - 1]);
            }
        };

        auto insertTopSpot = [&topSpots, &topSpotCount](const ScoredSpotLight& candidate)
        {
            if (topSpotCount < kMaxSubmittedSpotLights)
            {
                topSpots[topSpotCount++] = candidate;
            }
            else if (candidate.score > topSpots[topSpotCount - 1].score)
            {
                topSpots[topSpotCount - 1] = candidate;
            }
            else
            {
                return;
            }

            for (u32 i = topSpotCount - 1; i > 0; --i)
            {
                if (topSpots[i].score <= topSpots[i - 1].score)
                {
                    break;
                }
                std::swap(topSpots[i], topSpots[i - 1]);
            }
        };

        ECS::Query<ECS::Read<Scene::PointLightComponent>> pointQuery(*ctx.registry);
        pointQuery.ForEachWithEntity(
            [&insertTopPoint, &cameraPos, registry = ctx.registry](ECS::Entity entity,
                                                                    const Scene::PointLightComponent& light)
            {
                if (!Scene::IsEntityActiveInHierarchy(entity, *registry))
                {
                    return;
                }

                if (light.intensity <= 0.0f || light.radius <= 0.0f)
                {
                    return;
                }

                const auto* transform = registry->TryGetComponent<Scene::TransformComponent>(entity);
                if (transform == nullptr)
                {
                    return;
                }

                const Vec3 position = transform->worldMatrix.GetTranslation();
                const f32 distSq = cameraPos.DistanceSquared(position);
                const f32 radiusSq = light.radius * light.radius;
                const f32 score = (light.intensity * radiusSq) / (distSq + 1.0f);

                ScoredPointLight candidate{};
                candidate.score = score;
                candidate.light.position = position;
                candidate.light.color = light.color;
                candidate.light.intensity = light.intensity;
                candidate.light.radius = light.radius;
                insertTopPoint(candidate);
            });

        ECS::Query<ECS::Read<Scene::SpotLightComponent>> spotQuery(*ctx.registry);
        spotQuery.ForEachWithEntity(
            [&insertTopSpot, &cameraPos, registry = ctx.registry](ECS::Entity entity,
                                                                   const Scene::SpotLightComponent& light)
            {
                if (!Scene::IsEntityActiveInHierarchy(entity, *registry))
                {
                    return;
                }

                if (light.intensity <= 0.0f || light.range <= 0.0f)
                {
                    return;
                }

                const auto* transform = registry->TryGetComponent<Scene::TransformComponent>(entity);
                if (transform == nullptr)
                {
                    return;
                }

                const Vec3 position = transform->worldMatrix.GetTranslation();
                const f32 distSq = cameraPos.DistanceSquared(position);
                const f32 rangeSq = light.range * light.range;
                const f32 score = (light.intensity * rangeSq) / (distSq + 1.0f);

                ScoredSpotLight candidate{};
                candidate.score = score;
                candidate.light.position = position;
                candidate.light.direction = light.direction;
                candidate.light.color = light.color;
                candidate.light.intensity = light.intensity;
                candidate.light.range = light.range;
                candidate.light.innerAngle = light.innerAngle;
                candidate.light.outerAngle = light.outerAngle;
                insertTopSpot(candidate);
            });

        Render::PointLightData submittedPoints[kMaxSubmittedPointLights]{};
        for (u32 i = 0; i < topPointCount; ++i)
        {
            submittedPoints[i] = topPoints[i].light;
        }

        Render::SpotLightData submittedSpots[kMaxSubmittedSpotLights]{};
        for (u32 i = 0; i < topSpotCount; ++i)
        {
            submittedSpots[i] = topSpots[i].light;
        }

        renderer.SetPointLights(Span<const Render::PointLightData>(submittedPoints, topPointCount));
        renderer.SetSpotLights(Span<const Render::SpotLightData>(submittedSpots, topSpotCount));
    }

    // ── Window resize ───────────────────────────────────────────────────
    {
        u32 fbW = platform.GetWindow().FramebufferWidth();
        u32 fbH = platform.GetWindow().FramebufferHeight();
        if (fbW > 0 && fbH > 0 &&
            (fbW != m_lastFbWidth || fbH != m_lastFbHeight))
        {
            renderer.OnResize(fbW, fbH);
            m_camera.GetCamera().SetAspectRatio(fbW, fbH);
            m_lastFbWidth  = fbW;
            m_lastFbHeight = fbH;
        }
    }

    if (ctx.registry != nullptr)
    {
        m_selectionSystem.SyncFromEditorState(m_state);
        m_selectionSystem.Validate(*ctx.registry);
        m_selectionSystem.ApplyToEditorState(m_state);
    }

    // ── Render ──────────────────────────────────────────────────────────
    if (!renderer.BeginFrame())
    {
        ++m_frameCount;
        return;
    }

    const Render::EditorSelectionDebugView selectionDebugView = m_selectionSystem.DebugView();
    const bool outlinePassNeeded =
        ((m_preferences.selectionVisualMode == SelectionVisualMode::Outline) && m_selectionSystem.HasSelection())
        || (selectionDebugView == Render::EditorSelectionDebugView::Mask);

    // ── Scene draw submission ───────────────────────────────────────────
    // Must be after BeginFrame() since it resets the draw queue.
    if (ctx.registry != nullptr && ctx.assetRegistry != nullptr)
    {
        m_selectionSystem.BeginRenderableRegistration();
        bool enableFrustumCulling = true;
        bool enableOcclusionCulling = false;
        Render::WindSettings windSettings{};
        Scene::AntiAliasingMode antiAliasingMode = Scene::AntiAliasingMode::None;
        bool enableSSAO = false;
        f32 ssaoRadius = 0.5f;
        f32 ssaoBias = 0.025f;
        f32 ssaoIntensity = 1.0f;
        bool enableFog = false;
        Vec3 fogColor = Vec3(0.5f, 0.6f, 0.7f);
        f32 fogDensity = 0.02f;
        bool enableExposure = false;
        bool autoExposure = false;
        f32 exposure = 1.0f;
        bool enableToneMapping = false;
        bool enableBloom = false;
        f32 bloomThreshold = 1.0f;
        f32 bloomIntensity = 0.8f;
        bool enableGammaCorrection = false;
        f32 gamma = 2.2f;
        bool enableColorGrading = false;
        f32 saturation = 1.0f;
        f32 fxaaEdgeThreshold = 0.10f;
        f32 fxaaSubpixelBlend = 0.55f;
        f32 smaaEdgeThreshold = 0.08f;
        f32 smaaMaxSearchSteps = 24.0f;
        f32 smaaCornerRounding = 12.0f;
        f32 taaBaseBlend = 0.16f;
        f32 taaMotionBlend = 0.55f;
        f32 taaDepthRejection = 0.002f;
        f32 taaSharpness = 0.22f;
        bool terrainGpuDebugMode = false;
        bool terrainForceFlatShader = false;
        bool terrainDisableShadows = false;
        bool terrainDisableOverlays = false;
        bool terrainDisableLayerBlending = false;
        i32 terrainForceLod = -1;
        u32 terrainMaxSubmittedChunks = 0;
        u32 terrainTotalChunks = 0u;
        u32 terrainVisibleChunks = 0u;
        u32 terrainSubmittedChunks = 0u;
        u32 terrainCulledChunks = 0u;
        u32 terrainSubmittedDraws = 0u;
        u32 terrainBatchCount = 0u;
        u32 terrainPipelineBinds = 0u;
        u32 terrainMaterialBinds = 0u;
        u32 terrainDescriptorBinds = 0u;
        u32 terrainIndexBufferBinds = 0u;
        u32 terrainVertexBufferBinds = 0u;
        u64 terrainSubmittedTriangles = 0ull;
        u64 terrainSubmittedVertices = 0ull;
        std::array<u32, 4u> terrainLodDistribution = { 0u, 0u, 0u, 0u };
        u32 foliageTotalInstances = 0u;
        u32 foliageVisibleInstances = 0u;
        u32 foliageCulledInstances = 0u;
        u32 foliageDrawCalls = 0u;
        u32 foliageBatches = 0u;
        u32 foliageCellsTotal = 0u;
        u32 grassCellsTotal = 0u;
        u32 foliageCellsVisible = 0u;
        u32 grassCellsVisible = 0u;
        u32 grassCellsChecked = 0u;
        u32 dirtyFoliageCells = 0u;
        u32 foliageCellBatchesRebuilt = 0u;
        u32 grassCellBatchesRebuilt = 0u;
        u32 grassInstanceCount = 0u;
        u32 visibleGrassInstances = 0u;
        u32 treeInstanceCount = 0u;
        u32 grassInstancesSubmitted = 0u;
        u32 grassInstancesSkippedByCellCulling = 0u;
        u32 foliageInstanceBufferUploads = 0u;
        u32 grassInstanceBufferUploads = 0u;
        u64 foliageUploadBytes = 0ull;
        u64 grassUploadBytes = 0ull;
        u32 foliageVectorReallocations = 0u;
        u32 foliageDescriptorUpdates = 0u;
        u32 foliageMaterialBinds = 0u;
        u32 foliageShaderBinds = 0u;
        u32 grassSortingCount = 0u;
        u32 grassCollisionRegistrations = 0u;
        u32 grassRaycastRegistrations = 0u;
        u32 grassDebugRowsDrawn = 0u;
        u32 shadowCastingFoliageInstances = 0u;
        u32 foliageShadowDrawCalls = 0u;
        u32 grassShadowDrawCalls = 0u;
        u32 foliageTypeCount = 0u;
        u32 foliageHismTreeCount = 0u;
        u32 foliageClusterNodeCount = 0u;
        u32 foliageVisibleLeafNodes = 0u;
        u32 foliageUploadedClusterBuffers = 0u;
        u32 foliageHismDrawCalls = 0u;
        u32 foliageHismSubmittedInstances = 0u;
        u32 foliageVisibleClusters = 0u;
        u32 foliageDirtyClusters = 0u;
        u32 foliageRebuiltClustersThisFrame = 0u;
        u32 foliageUploadedInstanceBuffersThisFrame = 0u;
        u32 foliageSubmittedBatches = 0u;
        u32 foliageSubmittedInstances = 0u;
        u32 foliageGrassSubmittedInstances = 0u;
        u32 foliageTreeSubmittedInstances = 0u;
        f32 foliageCpuTimeMs = 0.0f;
        f32 foliageCellCullCpuMs = 0.0f;
        f32 foliageBatchRebuildCpuMs = 0.0f;
        f32 foliageInstanceUploadCpuMs = 0.0f;
        f32 foliageSubmissionCpuMs = 0.0f;
        f32 foliageHismCullCpuMs = 0.0f;
        f32 foliageHismSubmitCpuMs = 0.0f;
        f32 foliagePaintingCpuMs = 0.0f;
        f32 foliageEraseQueryCpuMs = 0.0f;
        Scene::RenderSettingsComponent* activeRenderSettings = nullptr;

        ECS::Query<ECS::Write<Scene::RenderSettingsComponent>> renderSettingsQuery(*ctx.registry);
        renderSettingsQuery.ForEach([&](Scene::RenderSettingsComponent& settings)
            {
                activeRenderSettings = &settings;
                enableFrustumCulling = settings.enableFrustumCulling;
                enableOcclusionCulling = settings.enableOcclusionCulling;
                windSettings.enabled = settings.enableWind;
                windSettings.freezeTime = settings.freezeWindTime;
                windSettings.speed = settings.windSpeed;
                windSettings.strength = settings.windStrength;
                windSettings.direction = settings.windDirection;
                terrainGpuDebugMode = settings.terrainGpuDebugMode;
                terrainForceFlatShader = settings.terrainForceFlatShader;
                terrainDisableShadows = settings.terrainDisableShadows;
                terrainDisableOverlays = settings.terrainDisableOverlays;
                terrainDisableLayerBlending = settings.terrainDisableLayerBlending;
                terrainForceLod = settings.terrainForceLod;
                terrainMaxSubmittedChunks = settings.terrainMaxSubmittedChunks;
            });

        renderer.SetWindSettings(windSettings);

        (void)enableOcclusionCulling;
        ECS::Query<ECS::Read<Scene::PostProcessSettingsComponent>> postProcessQuery(*ctx.registry);
        postProcessQuery.ForEach([&](const Scene::PostProcessSettingsComponent& settings)
            {
                antiAliasingMode = settings.antiAliasingMode;
                enableSSAO = settings.enableSSAO;
                ssaoRadius = settings.ssaoRadius;
                ssaoBias = settings.ssaoBias;
                ssaoIntensity = settings.ssaoIntensity;
                enableFog = settings.enableFog;
                fogColor = settings.fogColor;
                fogDensity = settings.fogDensity;
                enableExposure = settings.enableExposure;
                autoExposure = settings.autoExposure;
                exposure = settings.exposure;
                enableToneMapping = settings.enableToneMapping;
                enableBloom = settings.enableBloom;
                bloomThreshold = settings.bloomThreshold;
                bloomIntensity = settings.bloomIntensity;
                enableGammaCorrection = settings.enableGammaCorrection;
                gamma = settings.gamma;
                enableColorGrading = settings.enableColorGrading;
                saturation = settings.saturation;
                fxaaEdgeThreshold = settings.fxaaEdgeThreshold;
                fxaaSubpixelBlend = settings.fxaaSubpixelBlend;
                smaaEdgeThreshold = settings.smaaEdgeThreshold;
                smaaMaxSearchSteps = settings.smaaMaxSearchSteps;
                smaaCornerRounding = settings.smaaCornerRounding;
                taaBaseBlend = settings.taaBaseBlend;
                taaMotionBlend = settings.taaMotionBlend;
                taaDepthRejection = settings.taaDepthRejection;
                taaSharpness = settings.taaSharpness;
            });

        renderer.SetSSAO(enableSSAO, ssaoRadius, ssaoBias, ssaoIntensity);
        Render::PostProcessStageSettings postSettings{};
        postSettings.antiAliasingMode = static_cast<Render::AntiAliasingMode>(
            static_cast<int>(antiAliasingMode));
        postSettings.enableFog = enableFog;
        postSettings.fogColor = fogColor;
        postSettings.fogDensity = fogDensity;
        postSettings.enableExposure = enableExposure;
        postSettings.autoExposure = autoExposure;
        postSettings.exposure = exposure;
        postSettings.enableToneMapping = enableToneMapping;
        postSettings.enableBloom = enableBloom;
        postSettings.bloomThreshold = bloomThreshold;
        postSettings.bloomIntensity = bloomIntensity;
        postSettings.enableGammaCorrection = enableGammaCorrection;
        postSettings.gamma = gamma;
        postSettings.enableColorGrading = enableColorGrading;
        postSettings.saturation = saturation;
        postSettings.fxaaEdgeThreshold = fxaaEdgeThreshold;
        postSettings.fxaaSubpixelBlend = fxaaSubpixelBlend;
        postSettings.smaaEdgeThreshold = smaaEdgeThreshold;
        postSettings.smaaMaxSearchSteps = smaaMaxSearchSteps;
        postSettings.smaaCornerRounding = smaaCornerRounding;
        postSettings.taaBaseBlend = taaBaseBlend;
        postSettings.taaMotionBlend = taaMotionBlend;
        postSettings.taaDepthRejection = taaDepthRejection;
        postSettings.taaSharpness = taaSharpness;
        renderer.SetPostProcessSettings(postSettings);

        Frustum cameraFrustum{};
        bool hasCameraFrustum = false;
        if (enableFrustumCulling)
        {
            cameraFrustum = Frustum(activeRenderCameraViewProjection);
            hasCameraFrustum = true;
        }

        struct CachedPrimitiveMesh
        {
            bool                resolved = false;
            bool                valid    = false;
            std::vector<u8>     ownedBytes{};
            Asset::GenaMeshView mesh{};
        };

        constexpr u32 kBuiltInPrimitiveCount = static_cast<u32>(Scene::MeshGeometryType::TerrainPatch) + 1u;
        CachedPrimitiveMesh primitiveMeshCache[kBuiltInPrimitiveCount]{};
        const bool viewportWireframeDebug =
            m_viewportDebugView == Render::EditorViewportDebugView::Wireframe;
        const bool viewportEdgedFacesDebug =
            m_viewportDebugView == Render::EditorViewportDebugView::EdgedFaces;

        // ── PERF: Hoist project root string once per frame ────────────
        // m_ProjectRoot.string() heap-allocates each call.  For a dense
        // scene like Sponza with hundreds of submeshes, this was the
        // single largest CPU cost in the submission loop.
        const std::string projectRootStr = m_ProjectRoot.string();
        const char* projectRootCStr = projectRootStr.c_str();
        const bool hasProjectRoot = !m_ProjectRoot.empty();
        std::unordered_map<Scene::TerrainComponent*, Render::BindlessMeshDrawDesc> terrainPreparedDrawCache{};
        terrainPreparedDrawCache.reserve(8u);

        ECS::Query<ECS::Write<Scene::MeshComponent>, ECS::Read<Scene::TransformComponent>> meshQuery(*ctx.registry);
        meshQuery.ForEachWithEntity(
            [this,
             &renderer,
             &cameraFrustum,
             hasCameraFrustum,
             enableFrustumCulling,
             &primitiveMeshCache,
             &activeRenderCameraPosition,
             &terrainPreparedDrawCache,
             projectRootCStr,
             hasProjectRoot,
                 viewportWireframeDebug,
                 viewportEdgedFacesDebug,
                 &terrainGpuDebugMode,
                 &terrainForceFlatShader,
                 &terrainDisableShadows,
                 &terrainDisableOverlays,
                 &terrainDisableLayerBlending,
                 &terrainForceLod,
                 &terrainMaxSubmittedChunks,
                 &terrainTotalChunks,
                 &terrainVisibleChunks,
                 &terrainSubmittedChunks,
                 &terrainCulledChunks,
                 &terrainSubmittedDraws,
                 &terrainBatchCount,
                 &terrainPipelineBinds,
                 &terrainMaterialBinds,
                 &terrainDescriptorBinds,
                  &terrainIndexBufferBinds,
                  &terrainVertexBufferBinds,
                  &terrainSubmittedTriangles,
                  &terrainSubmittedVertices,
                  &terrainLodDistribution,
                  &foliageTotalInstances,
                  &foliageVisibleInstances,
                   &foliageCulledInstances,
                   &foliageDrawCalls,
                   &foliageBatches,
                   &foliageCellsTotal,
                   &grassCellsTotal,
                   &foliageCellsVisible,
                   &grassCellsVisible,
                   &grassCellsChecked,
                   &dirtyFoliageCells,
                   &foliageCellBatchesRebuilt,
                   &grassCellBatchesRebuilt,
                   &grassInstanceCount,
                   &visibleGrassInstances,
                   &treeInstanceCount,
                   &grassInstancesSubmitted,
                   &grassInstancesSkippedByCellCulling,
                   &foliageInstanceBufferUploads,
                   &grassInstanceBufferUploads,
                   &foliageUploadBytes,
                   &grassUploadBytes,
                   &foliageVectorReallocations,
                   &foliageDescriptorUpdates,
                   &foliageMaterialBinds,
                   &foliageShaderBinds,
                   &grassSortingCount,
                   &grassCollisionRegistrations,
                   &grassRaycastRegistrations,
                   &grassDebugRowsDrawn,
                   &shadowCastingFoliageInstances,
                   &foliageShadowDrawCalls,
                   &grassShadowDrawCalls,
                   &foliageCellCullCpuMs,
                   &foliageBatchRebuildCpuMs,
                   &foliageInstanceUploadCpuMs,
                   &foliageSubmissionCpuMs,
                   &foliageTypeCount,
                   &foliageHismTreeCount,
                   &foliageClusterNodeCount,
                   &foliageVisibleLeafNodes,
                   &foliageUploadedClusterBuffers,
                   &foliageHismDrawCalls,
                   &foliageHismSubmittedInstances,
                   &foliageVisibleClusters,
                   &foliageDirtyClusters,
                   &foliageRebuiltClustersThisFrame,
                   &foliageUploadedInstanceBuffersThisFrame,
                   &foliageSubmittedBatches,
                   &foliageSubmittedInstances,
                   &foliageGrassSubmittedInstances,
                   &foliageTreeSubmittedInstances,
                   &foliageCpuTimeMs,
                   &foliageHismCullCpuMs,
                   &foliageHismSubmitCpuMs,
                   &foliagePaintingCpuMs,
                   &foliageEraseQueryCpuMs](
                ECS::Entity entity,
                Scene::MeshComponent& mesh,
                const Scene::TransformComponent& transform)
            {
                if (!Scene::IsEntityActiveInHierarchy(entity, *m_ctx->registry) || !mesh.visible)
                {
                    return;
                }

                auto submitResolvedMeshHandle = [&](Asset::AssetHandleBase handle,
                                                    bool usingBuiltInPrimitiveMesh,
                                                    Asset::AssetID sourceMeshAssetId,
                                                    const AABB* localBoundsOverride = nullptr,
                                                    Scene::TerrainComponent* terrainOverride = nullptr,
                                                    Asset::AssetHandleBase sharedIndexHandleOverride = Asset::AssetHandleBase::Invalid())
                {
                    if (!handle.IsValid())
                    {
                        return;
                    }

                    Asset::GenaMeshView meshView{};
                    bool meshValid = false;
                    const u64 meshKey = sourceMeshAssetId.IsValid()
                        ? BuildAssetKey(sourceMeshAssetId)
                        : BuildMeshKey(handle);

                    const auto cachedMeshView = s_meshViewCache.find(meshKey);
                    if (cachedMeshView != s_meshViewCache.end())
                    {
                        meshView = cachedMeshView->second.mesh;
                        meshValid = cachedMeshView->second.valid;
                    }

                    if (!meshValid && usingBuiltInPrimitiveMesh)
                    {
                        const u32 primitiveIndex = static_cast<u32>(mesh.geometryType);
                        if (primitiveIndex >= kBuiltInPrimitiveCount)
                        {
                            return;
                        }

                        auto& cached = primitiveMeshCache[primitiveIndex];
                        if (!cached.resolved)
                        {
                            cached.resolved = true;
                            const auto stateResult = m_ctx->assetRegistry->GetState(handle);
                            if (stateResult.IsOk() &&
                                stateResult.Value() == Asset::AssetLoadState::Loaded)
                            {
                                const auto dataResult = m_ctx->assetRegistry->GetBinaryData(handle);
                                if (dataResult.IsOk())
                                {
                                    const Span<const u8> data = dataResult.Value();
                                    if (data.Data() != nullptr && data.Size() > 0)
                                    {
                                        cached.ownedBytes.assign(data.Data(), data.Data() + data.Size());
                                        (void)TryParseMeshViewFromOwnedBytes(cached.ownedBytes, cached.mesh, cached.valid);
                                    }
                                }
                            }
                        }

                        meshView = cached.mesh;
                        meshValid = cached.valid;
                    }
                    else if (!meshValid)
                    {
                        const auto stateResult = m_ctx->assetRegistry->GetState(handle);
                        if (stateResult.IsOk() &&
                            stateResult.Value() == Asset::AssetLoadState::Loaded)
                        {
                            const auto dataResult = m_ctx->assetRegistry->GetBinaryData(handle);
                            if (dataResult.IsOk())
                            {
                                const Span<const u8> data = dataResult.Value();
                                if (data.Data() != nullptr && data.Size() > 0)
                                {
                                    CachedMeshView cached{};
                                    cached.ownedBytes.assign(data.Data(), data.Data() + data.Size());
                                    if (TryParseMeshViewFromOwnedBytes(cached.ownedBytes, cached.mesh, cached.valid))
                                    {
                                        cached.hasSkeletalData = TryParseSkeletalDataFromMeshView(
                                            sourceMeshAssetId,
                                            cached.mesh,
                                            cached.skeleton,
                                            cached.clips);
                                        if (cached.hasSkeletalData)
                                        {
                                            cached.skeleton.assetId = sourceMeshAssetId;
                                            for (Scene::AnimationClip& clip : cached.clips)
                                            {
                                                clip.skeleton = &cached.skeleton;
                                                clip.skeletonAssetId = cached.skeleton.assetId;
                                            }
                                        }
                                        meshView = cached.mesh;
                                        meshValid = true;
                                        s_meshViewCache.insert_or_assign(meshKey, std::move(cached));
                                    }
                                }
                            }
                        }
                    }

                    if (!meshValid || meshView.indexCount == 0)
                    {
                        return;
                    }

                    u64 sharedIndexBufferKey = 0u;
                    if (terrainOverride != nullptr && sharedIndexHandleOverride.IsValid())
                    {
                        const u64 sharedMeshKey = BuildMeshKey(sharedIndexHandleOverride);
                        Asset::GenaMeshView sharedIndexView{};
                        bool sharedIndexValid = false;

                        const auto cachedSharedIndex = s_meshViewCache.find(sharedMeshKey);
                        if (cachedSharedIndex != s_meshViewCache.end())
                        {
                            sharedIndexView = cachedSharedIndex->second.mesh;
                            sharedIndexValid = cachedSharedIndex->second.valid;
                        }

                        if (!sharedIndexValid)
                        {
                            const auto sharedStateResult = m_ctx->assetRegistry->GetState(sharedIndexHandleOverride);
                            if (sharedStateResult.IsOk()
                                && sharedStateResult.Value() == Asset::AssetLoadState::Loaded)
                            {
                                const auto sharedDataResult = m_ctx->assetRegistry->GetBinaryData(sharedIndexHandleOverride);
                                if (sharedDataResult.IsOk())
                                {
                                    const Span<const u8> sharedData = sharedDataResult.Value();
                                    if (sharedData.Data() != nullptr && sharedData.Size() > 0)
                                    {
                                        CachedMeshView cachedShared{};
                                        cachedShared.ownedBytes.assign(sharedData.Data(), sharedData.Data() + sharedData.Size());
                                        if (TryParseMeshViewFromOwnedBytes(cachedShared.ownedBytes, cachedShared.mesh, cachedShared.valid))
                                        {
                                            sharedIndexView = cachedShared.mesh;
                                            sharedIndexValid = cachedShared.valid;
                                            s_meshViewCache.insert_or_assign(sharedMeshKey, std::move(cachedShared));
                                        }
                                    }
                                }
                            }
                        }

                        if (sharedIndexValid
                            && sharedIndexView.indexCount > 0u
                            && sharedIndexView.indexElementSize == meshView.indexElementSize
                            && sharedIndexView.vertexCount == meshView.vertexCount)
                        {
                            meshView.indexData = sharedIndexView.indexData;
                            meshView.indexCount = sharedIndexView.indexCount;
                            meshView.subMeshData = Span<const u8>{};
                            meshView.subMeshCount = 0u;
                            meshView.subMeshStride = 0u;
                            sharedIndexBufferKey = sharedMeshKey;
                        }
                    }

                    Render::BindlessMeshDrawDesc draw{};
                    draw.meshKey          = meshKey;
                    draw.vertexData       = meshView.vertexData;
                    draw.indexData        = meshView.indexData;
                    draw.vertexStride     = meshView.vertexStride;
                    draw.indexElementSize = meshView.indexElementSize;
                    draw.sharedIndexBufferKey = sharedIndexBufferKey;
                    draw.model            = transform.worldMatrix;

                    Scene::SkeletalMeshComponent* skeletalMeshComp =
                        m_ctx->registry->TryGetComponent<Scene::SkeletalMeshComponent>(entity);
                    const Scene::SkeletalPoseComponent* skeletalPoseComp =
                        m_ctx->registry->TryGetComponent<Scene::SkeletalPoseComponent>(entity);
                    bool entityEnableSkinning = false;
                    u32 entityBonePaletteOffset = Render::Renderer::kInvalidBonePaletteOffset;
                    u32 entityBoneCount = 0;
                    if (skeletalMeshComp != nullptr
                        && skeletalMeshComp->IsValid()
                        && skeletalPoseComp != nullptr
                        && skeletalPoseComp->poseValid
                        && !skeletalPoseComp->finalBoneMatrices.empty())
                    {
                        entityBonePaletteOffset = renderer.UploadBoneMatrices(
                            Span<const Mat4x4>(
                                skeletalPoseComp->finalBoneMatrices.data(),
                                skeletalPoseComp->finalBoneMatrices.size()));
                        if (entityBonePaletteOffset != Render::Renderer::kInvalidBonePaletteOffset)
                        {
                            entityEnableSkinning = true;
                            entityBoneCount = static_cast<u32>(skeletalPoseComp->finalBoneMatrices.size());
                        }
                    }

                    const auto* entityMaterial = m_ctx->registry->TryGetComponent<Scene::MaterialComponent>(entity);
                    const u32 subMeshCount = meshView.subMeshCount > 0 ? meshView.subMeshCount : 1u;
                    const bool applyEditorSubMeshProxy =
                        (m_state.mode == EditorMode::Edit) && meshView.subMeshCount > 0;
                    if (meshView.subMeshCount == 0 && sourceMeshAssetId.IsValid() && mesh.materialSlots.size() > 1)
                    {
                        static u64 s_lastNoSubmeshWarnMeshKey = 0;
                        if (s_lastNoSubmeshWarnMeshKey != draw.meshKey)
                        {
                            s_lastNoSubmeshWarnMeshKey = draw.meshKey;
                            GEN_LOG_WARN(
                                kLogCategory,
                                "[SubmeshDebug] meshKey=%llu has materialSlotCount=%u but no submesh metadata; viewport will render as single material range. Reimport mesh to regenerate .gena with submeshes.",
                                static_cast<unsigned long long>(draw.meshKey),
                                static_cast<unsigned int>(mesh.materialSlots.size()));
                        }
                    }

                    for (u32 subMeshIndex = 0; subMeshIndex < subMeshCount; ++subMeshIndex)
                    {
                        Render::BindlessMeshDrawDesc subDraw = draw;
                        const bool isTerrainDebugDraw = localBoundsOverride != nullptr;
                        const bool disableTerrainDebugOverlays = terrainGpuDebugMode && terrainDisableOverlays && (terrainOverride != nullptr);
                        if (viewportWireframeDebug && !disableTerrainDebugOverlays)
                        {
                            subDraw.debugDrawMode = Render::BindlessMeshDrawDesc::DebugDrawMode::Wireframe;
                            subDraw.materialType = Render::BindlessMeshDrawDesc::MaterialType::Unlit;
                            subDraw.textureIndex = 0u;
                            subDraw.baseColor = Vec4(0.08f, 0.92f, 0.72f, 1.0f);
                            subDraw.roughness = 1.0f;
                            subDraw.metallic = 0.0f;
                            subDraw.alphaType = Render::BindlessMeshDrawDesc::AlphaType::Opaque;
                        }
                        else if (viewportEdgedFacesDebug && isTerrainDebugDraw && !disableTerrainDebugOverlays)
                        {
                            subDraw.debugDrawMode = Render::BindlessMeshDrawDesc::DebugDrawMode::EdgedFaces;
                            subDraw.materialType = Render::BindlessMeshDrawDesc::MaterialType::Unlit;
                            subDraw.textureIndex = 0u;
                            subDraw.baseColor = Vec4(0.02f, 0.02f, 0.02f, 1.0f);
                            subDraw.roughness = 1.0f;
                            subDraw.metallic = 0.0f;
                            subDraw.alphaType = Render::BindlessMeshDrawDesc::AlphaType::Opaque;
                        }
                        const bool subMeshCastShadows = mesh.GetSubMeshCastShadows(subMeshIndex);
                        subDraw.castShadows = mesh.castShadows && subMeshCastShadows;
                        if (terrainGpuDebugMode && terrainDisableShadows && terrainOverride != nullptr)
                        {
                            subDraw.castShadows = false;
                        }
                        subDraw.enableSkinning = entityEnableSkinning;
                        subDraw.bonePaletteOffset = entityBonePaletteOffset;
                        subDraw.boneCount = entityBoneCount;
                        Asset::AssetID slotMaterialAssetId = Asset::AssetID::Invalid();
                        u32 debugMaterialIndex = 0;
                        AABB localBounds{};
                        bool hasLocalBounds = false;

                        if (meshView.subMeshCount > 0)
                        {
                            const Asset::GenaMeshSubMesh subMesh = meshView.GetSubMesh(subMeshIndex);
                            subDraw.indexOffset = subMesh.indexOffset;
                            subDraw.indexCount = subMesh.indexCount;
                            debugMaterialIndex = subMesh.materialIndex;

                            if (meshView.HasSubMeshBounds())
                            {
                                localBounds = meshView.GetSubMeshBounds(subMeshIndex);
                                hasLocalBounds = localBounds.IsValid();
                            }
                            else
                            {
                                hasLocalBounds = ComputeIndexRangeLocalBounds(
                                    meshView,
                                    subMesh.indexOffset,
                                    subMesh.indexCount,
                                    localBounds);
                            }

                            if (applyEditorSubMeshProxy)
                            {
                                const Vec3 localPivot = GetSubMeshLocalPivot(localBounds);
                                const SubMeshProxyTransform proxy =
                                    m_subMeshProxyStore.Get(entity, subMeshIndex);
                                subDraw.model = ComposeSubMeshProxyRenderMatrix(
                                    transform.worldMatrix,
                                    localPivot,
                                    proxy);
                                subDraw.rayTracingModel = transform.worldMatrix;
                                subDraw.hasRayTracingModelOverride = true;
                            }

                            slotMaterialAssetId = ResolveFoliageSubMeshMaterialSlot(
                                mesh.materialSlots,
                                subMesh.materialIndex,
                                Runtime::MaterialResolver::kInvalidSlotIndex,
                                subMeshIndex,
                                subMeshCount);
                        }
                        else
                        {
                            subDraw.indexOffset = 0;
                            subDraw.indexCount = meshView.indexCount;
                            if (localBoundsOverride != nullptr && localBoundsOverride->IsValid())
                            {
                                localBounds = *localBoundsOverride;
                                hasLocalBounds = true;
                            }
                            else
                            {
                                hasLocalBounds = ComputeIndexRangeLocalBounds(
                                    meshView,
                                    subDraw.indexOffset,
                                    subDraw.indexCount,
                                    localBounds);
                            }
                            if (!hasLocalBounds)
                            {
                                localBounds = GetMeshLocalBounds(mesh.geometryType);
                                hasLocalBounds = localBounds.IsValid();
                            }
                        }

                        if (subDraw.debugDrawMode == Render::BindlessMeshDrawDesc::DebugDrawMode::None)
                        {
                            subDraw.textureIndex = 0;
                            subDraw.baseColor = Vec4::One();
                        }

                        Scene::MaterialComponent liveMaterialOverride{};
                        const Scene::MaterialComponent* explicitOverride = nullptr;
                        if (subDraw.debugDrawMode == Render::BindlessMeshDrawDesc::DebugDrawMode::None
                            && slotMaterialAssetId.IsValid()
                            && m_materialEditorPanel.TryGetLiveOverrideForAsset(slotMaterialAssetId, liveMaterialOverride))
                        {
                            explicitOverride = &liveMaterialOverride;
                        }

                        Scene::MaterialComponent resolvedMaterial{};
                        bool hasResolvedMaterial = false;
                        if (subDraw.debugDrawMode == Render::BindlessMeshDrawDesc::DebugDrawMode::None)
                        {
                            const Runtime::MaterialResolveRequest materialRequest{
                                sourceMeshAssetId,
                                mesh.materialAssetId,
                                slotMaterialAssetId,
                                (meshView.subMeshCount > 0) ? debugMaterialIndex : Runtime::MaterialResolver::kInvalidSlotIndex,
                                entityMaterial,
                                explicitOverride};
                            hasResolvedMaterial =
                                m_materialResolver.TryResolveEffectiveMaterial(materialRequest, resolvedMaterial);
                        }

                        if (hasResolvedMaterial)
                        {
                            const u32 albedoTextureIndex = ResolveMaterialTextureIndex(resolvedMaterial, renderer);
                            const u32 emissiveTextureIndex = ResolveEmissiveTextureIndex(resolvedMaterial, renderer);
                            Runtime::MaterialResolver::ApplyMaterialToDraw(
                                resolvedMaterial,
                                albedoTextureIndex,
                                emissiveTextureIndex,
                                subDraw);
                        }

                        if (terrainOverride != nullptr
                            && subDraw.debugDrawMode == Render::BindlessMeshDrawDesc::DebugDrawMode::None)
                        {
                            auto preparedIt = terrainPreparedDrawCache.find(terrainOverride);
                            if (preparedIt == terrainPreparedDrawCache.end())
                            {
                                Render::BindlessMeshDrawDesc prepared = subDraw;
                                PrepareTerrainPaintDrawData(
                                    *terrainOverride,
                                    m_materialResolver,
                                    renderer,
                                    m_assetDatabase,
                                    m_cachedProjectRootStr.c_str(),
                                    prepared,
                                    terrainGpuDebugMode && terrainDisableLayerBlending);
                                if (terrainGpuDebugMode && terrainForceFlatShader)
                                {
                                    prepared.materialType = Render::BindlessMeshDrawDesc::MaterialType::Unlit;
                                    prepared.textureIndex = 0u;
                                    prepared.baseColor = Vec4(0.58f, 0.58f, 0.58f, 1.0f);
                                }
                                preparedIt = terrainPreparedDrawCache.emplace(terrainOverride, prepared).first;
                            }

                            const Render::BindlessMeshDrawDesc& prepared = preparedIt->second;
                            subDraw.textureIndex = prepared.textureIndex;
                            subDraw.baseColor = prepared.baseColor;
                            subDraw.materialType = prepared.materialType;
                            subDraw.roughness = prepared.roughness;
                            subDraw.specular = prepared.specular;
                            subDraw.metallic = prepared.metallic;
                            subDraw.twoSided = prepared.twoSided;
                            subDraw.terrainPaintLayerCount = prepared.terrainPaintLayerCount;
                            subDraw.terrainSplatMapCount = prepared.terrainSplatMapCount;
                            std::memcpy(subDraw.terrainSplatTextureIndices, prepared.terrainSplatTextureIndices, sizeof(subDraw.terrainSplatTextureIndices));
                            std::memcpy(subDraw.terrainLayerAlbedoTextureIndices, prepared.terrainLayerAlbedoTextureIndices, sizeof(subDraw.terrainLayerAlbedoTextureIndices));
                            std::memcpy(subDraw.terrainLayerNormalTextureIndices, prepared.terrainLayerNormalTextureIndices, sizeof(subDraw.terrainLayerNormalTextureIndices));
                            std::memcpy(subDraw.terrainLayerOrmTextureIndices, prepared.terrainLayerOrmTextureIndices, sizeof(subDraw.terrainLayerOrmTextureIndices));
                            std::memcpy(subDraw.terrainLayerBaseColors, prepared.terrainLayerBaseColors, sizeof(subDraw.terrainLayerBaseColors));
                            std::memcpy(subDraw.terrainLayerTiling, prepared.terrainLayerTiling, sizeof(subDraw.terrainLayerTiling));
                        }

                        if (hasLocalBounds)
                        {
                            const AABB worldBounds = TransformBounds(localBounds, subDraw.model);
                            if (!IsSubMeshVisibleInFrustum(
                                    cameraFrustum,
                                    hasCameraFrustum,
                                    enableFrustumCulling,
                                    localBounds,
                                    subDraw.model))
                            {
                                continue;
                            }

                            subDraw.editorSelectionObjectId = m_selectionSystem.RegisterRenderable(
                                entity,
                                meshView.subMeshCount > 0 ? subMeshIndex : EditorSelectionSystem::kInvalidSubMeshIndex,
                                worldBounds);
                            if (subDraw.editorSelectionObjectId != 0)
                            {
                                subDraw.editorSelectionFlags =
                                    m_selectionSystem.IsRenderableSelected(
                                        entity,
                                        meshView.subMeshCount > 0 ? subMeshIndex : EditorSelectionSystem::kInvalidSubMeshIndex)
                                        ? 1u
                                        : 0u;
                            }
                        }

                        LogStressMapSubmissionOnce(
                            entity,
                            draw.meshKey,
                            subMeshIndex,
                            debugMaterialIndex,
                            subDraw.indexOffset,
                            subDraw.indexCount);
                        const bool isTerrainSubmission =
                            (terrainOverride != nullptr)
                            && (subDraw.debugDrawMode == Render::BindlessMeshDrawDesc::DebugDrawMode::None);
                        if (isTerrainSubmission)
                        {
                            renderer.SubmitBindlessTerrainDraw(subDraw);
                        }
                        else
                        {
                            renderer.SubmitBindlessMeshDraw(subDraw);
                        }

                        if (viewportEdgedFacesDebug && !isTerrainDebugDraw)
                        {
                            Render::BindlessMeshDrawDesc overlayDraw = subDraw;
                            overlayDraw.debugDrawMode = Render::BindlessMeshDrawDesc::DebugDrawMode::Wireframe;
                            overlayDraw.materialType = Render::BindlessMeshDrawDesc::MaterialType::Unlit;
                            overlayDraw.textureIndex = 0u;
                            overlayDraw.baseColor = Vec4(0.02f, 0.02f, 0.02f, 1.0f);
                            overlayDraw.roughness = 1.0f;
                            overlayDraw.metallic = 0.0f;
                            overlayDraw.alphaType = Render::BindlessMeshDrawDesc::AlphaType::Opaque;
                            overlayDraw.castShadows = false;
                            renderer.SubmitBindlessMeshDraw(overlayDraw);
                        }
                    }
                };

                Scene::TerrainComponent* terrain = m_ctx->registry->TryGetComponent<Scene::TerrainComponent>(entity);
                const bool isRealTerrain = terrain != nullptr
                    && mesh.geometryType == Scene::MeshGeometryType::TerrainPatch
                    && terrain->IsValid();
                if (isRealTerrain)
                {
                    {
                        ZoneScopedN("Editor/TerrainSubmitChunks");
                        u32 validChunkCount = 0u;
                        const bool useChunkCap = terrainGpuDebugMode && terrainMaxSubmittedChunks > 0u;
                        std::unordered_set<u64> terrainBatchKeys{};
                        terrainTotalChunks += static_cast<u32>(terrain->chunks.size());
                        for (const Scene::TerrainChunk& chunk : terrain->chunks)
                        {
                            bool chunkVisible = true;
                            const AABB chunkLocalBounds = GetTerrainChunkLocalBounds(*terrain, chunk);

                            if (terrain->maxRenderDistance > 0.0f)
                            {
                                const Vec3 chunkCenterWorld = transform.worldMatrix.TransformPoint(chunkLocalBounds.Center());
                                const Vec3 toCamera = chunkCenterWorld - activeRenderCameraPosition;
                                const f32 maxRenderDistanceSq = terrain->maxRenderDistance * terrain->maxRenderDistance;
                                if (toCamera.LengthSquared() > maxRenderDistanceSq)
                                {
                                    chunkVisible = false;
                                }
                            }

                            if (chunkVisible)
                            {
                                chunkVisible = IsSubMeshVisibleInFrustum(
                                    cameraFrustum,
                                    hasCameraFrustum,
                                    enableFrustumCulling,
                                    chunkLocalBounds,
                                    transform.worldMatrix);
                            }

                            if (!chunkVisible)
                            {
                                terrainCulledChunks += 1u;
                                continue;
                            }

                            terrainVisibleChunks += 1u;

                            if (useChunkCap && validChunkCount >= terrainMaxSubmittedChunks)
                            {
                                terrainCulledChunks += 1u;
                                continue;
                            }

                            u32 resolvedLod = 0u;
                            const Asset::AssetHandleBase chunkRenderMesh = ResolveTerrainChunkRenderMeshWithOverride(
                                chunk,
                                terrainGpuDebugMode ? terrainForceLod : -1,
                                &resolvedLod);
                            if (!chunkRenderMesh.IsValid())
                            {
                                continue;
                            }

                            ++validChunkCount;
                            terrainSubmittedChunks += 1u;
                            terrainSubmittedDraws += 1u;
                            if (resolvedLod < terrainLodDistribution.size())
                            {
                                terrainLodDistribution[resolvedLod] += 1u;
                            }

                            const u64 terrainMeshKey = BuildMeshKey(chunkRenderMesh);
                            const auto chunkCacheIt = s_meshViewCache.find(terrainMeshKey);
                            if (chunkCacheIt != s_meshViewCache.end() && chunkCacheIt->second.valid)
                            {
                                if (chunkCacheIt->second.mesh.subMeshCount > 1u)
                                {
                                    terrainSubmittedDraws += (chunkCacheIt->second.mesh.subMeshCount - 1u);
                                }
                                terrainSubmittedTriangles += static_cast<u64>(chunkCacheIt->second.mesh.indexCount / 3u);
                                terrainSubmittedVertices += static_cast<u64>(chunkCacheIt->second.mesh.vertexCount);
                            }
                            const Asset::AssetHandleBase sharedIndexHandle =
                                ResolveTerrainChunkSharedIndexWithLod(chunk, resolvedLod);
                            const u64 terrainMaterialKey = BuildAssetKey(terrain->material);
                            const u64 indexKey = sharedIndexHandle.IsValid()
                                ? BuildMeshKey(sharedIndexHandle)
                                : BuildMeshKey(chunkRenderMesh);
                            u64 terrainDescriptorKey = 0u;
                            if (!terrain->effectiveWeightmaps.empty() && terrain->effectiveWeightmaps[0].gpuTexture.IsValid())
                            {
                                terrainDescriptorKey = static_cast<u64>(terrain->effectiveWeightmaps[0].gpuTexture.index) + 1ull;
                            }
                            u64 terrainBatchKey = HashCombine(0xcbf29ce484222325ull, terrainMaterialKey);
                            terrainBatchKey = HashCombine(terrainBatchKey, terrainDescriptorKey);
                            terrainBatchKey = HashCombine(terrainBatchKey, indexKey);
                            terrainBatchKey = HashCombine(terrainBatchKey, static_cast<u64>(resolvedLod));
                            if (terrainBatchKeys.insert(terrainBatchKey).second)
                            {
                                terrainBatchCount += 1u;
                            }

                            submitResolvedMeshHandle(
                                chunkRenderMesh,
                                false,
                                Asset::AssetID::Invalid(),
                                &chunkLocalBounds,
                                terrain,
                                sharedIndexHandle);
                        }
                        if (validChunkCount > 0u)
                        {
                            terrainPipelineBinds += 1u;
                            terrainMaterialBinds += 1u;
                            terrainDescriptorBinds += 1u;
                            terrainIndexBufferBinds += static_cast<u32>(terrainBatchKeys.size());
                            terrainVertexBufferBinds += validChunkCount;
                        }
                        TracyPlot("Editor/Terrain/SubmittedChunks", static_cast<int64_t>(validChunkCount));
                        TracyPlot(
                            "Editor/Terrain/PendingChunks",
                            static_cast<int64_t>(terrain->pendingChunkRebuildCount));
                    }

                    if (terrain->foliage.dirty && !terrain->foliage.deferHismRebuilds)
                    {
                        Scene::RebuildFoliageBatches(*terrain);
                    }

#if 0
                    if (!terrain->foliage.cells.empty())
                    {
                        ZoneScopedN("Editor/TerrainSubmitFoliage");
                        foliageTotalInstances += static_cast<u32>(terrain->foliage.instances.size());
                        grassInstanceCount += terrain->foliage.stats.grassInstanceCount;
                        treeInstanceCount += terrain->foliage.stats.treeInstanceCount;

                        u32 terrainVisibleInstances = 0u;
                        u32 terrainCulledInstances = 0u;
                        u32 terrainFoliageDrawCalls = 0u;
                        u32 terrainFoliageBatches = 0u;
                        u32 terrainShadowCastingInstances = 0u;
                        u32 terrainFoliageShadowDrawCalls = 0u;
                        u32 terrainGrassShadowDrawCalls = 0u;
                        u32 terrainInstanceUploads = 0u;
                        terrain->foliage.stats.visibleCells = 0u;
                        terrain->foliage.stats.visibleGrassCells = 0u;
                        terrain->foliage.stats.visibleGrassInstances = 0u;
                        terrain->foliage.stats.grassCellsChecked = 0u;
                        terrain->foliage.stats.rebuiltCellBatches = 0u;
                        terrain->foliage.stats.rebuiltGrassBatches = 0u;
                        terrain->foliage.stats.submittedInstances = 0u;
                        terrain->foliage.stats.skippedByCellCulling = 0u;
                        terrain->foliage.stats.cellCullCpuMs = 0.0f;
                        terrain->foliage.stats.batchRebuildCpuMs = 0.0f;
                        terrain->foliage.stats.instanceUploadCpuMs = 0.0f;
                        terrain->foliage.stats.submissionCpuMs = 0.0f;
                        terrain->foliage.stats.instanceBufferUploads = 0u;
                        terrain->foliage.stats.grassInstanceBufferUploads = 0u;
                        terrain->foliage.stats.uploadBytes = 0u;
                        terrain->foliage.stats.grassUploadBytes = 0u;
                        terrain->foliage.stats.vectorReallocations = 0u;
                        terrain->foliage.stats.descriptorUpdates = 0u;
                        terrain->foliage.stats.materialBinds = 0u;
                        terrain->foliage.stats.shaderBinds = 0u;
                        terrain->foliage.stats.grassDrawCalls = 0u;
                        terrain->foliage.stats.grassIndirectDrawCalls = 0u;
                        terrain->foliage.stats.grassBatchesSubmitted = 0u;
                        terrain->foliage.stats.grassSortingCount = 0u;
                        terrain->foliage.stats.grassCollisionRegistrations = 0u;
                        terrain->foliage.stats.grassRaycastRegistrations = 0u;

                        struct EditorGrassSubmissionCacheEntry
                        {
                            std::vector<Render::BindlessMeshDrawDesc> draws{};
                            u32 visibleGrassCells = 0u;
                            u32 grassCellsChecked = 0u;
                            u32 grassDrawCalls = 0u;
                            u32 grassBatchesSubmitted = 0u;
                            u32 grassInstancesSubmitted = 0u;
                            u32 grassShadowDrawCalls = 0u;
                        };

                        static std::unordered_map<u64, EditorGrassSubmissionCacheEntry> s_editorGrassSubmissionCache{};
                        const u64 terrainRuntimeKey = (static_cast<u64>(entity.generation) << 32ull)
                            | static_cast<u64>(entity.index);
                        EditorGrassSubmissionCacheEntry& grassSubmissionCache = s_editorGrassSubmissionCache[terrainRuntimeKey];

                        Scene::GrassVisibilityCache& grassVisibilityCache = terrain->foliage.grassVisibilityCache;
                        bool grassUnlimitedRange = false;
                        f32 grassMaxCullDistance = MaxFoliageTypeCullDistance(
                            terrain->foliage,
                            Scene::FoliageRenderType::Grass,
                            grassUnlimitedRange);
                        if (grassUnlimitedRange)
                        {
                            grassMaxCullDistance = std::max(
                                terrain->maxRenderDistance,
                                std::max(terrain->foliage.grassCellSize, 1.0f));
                        }

                        bool treeUnlimitedRange = false;
                        f32 treeMaxCullDistance = MaxFoliageTypeCullDistance(
                            terrain->foliage,
                            Scene::FoliageRenderType::Mesh,
                            treeUnlimitedRange);
                        if (treeUnlimitedRange)
                        {
                            treeMaxCullDistance = std::max(
                                terrain->maxRenderDistance,
                                std::max(terrain->foliage.treeCellSize, 1.0f));
                        }

                        const Mat4x4 inverseTerrainWorld = transform.worldMatrix.Inverse();
                        const Vec3 localCameraPosition = inverseTerrainWorld.TransformPoint(activeRenderCameraPosition);
                        const f32 safeGrassCellSize = std::max(terrain->foliage.grassCellSize, 1.0f);
                        const glm::ivec2 currentGrassVisibilityCell(
                            static_cast<i32>(std::floor(localCameraPosition.x / safeGrassCellSize)),
                            static_cast<i32>(std::floor(localCameraPosition.z / safeGrassCellSize)));

                        const bool canReuseCandidateCells =
                            !grassVisibilityCache.dirty
                            && grassVisibilityCache.lastCameraCell == currentGrassVisibilityCell
                            && FoliageFloatNear(grassVisibilityCache.lastCullDistance, grassMaxCullDistance, 0.001f);
                        std::vector<Render::BindlessMeshDrawDesc> rebuiltGrassDraws{};

                        std::vector<Scene::FoliageCellKey> candidateCellKeys{};
                        std::vector<Scene::FoliageCellKey> visibleCellKeys{};
                        if (canReuseCandidateCells)
                        {
                            candidateCellKeys = grassVisibilityCache.candidateCells;
                            terrain->foliage.stats.grassCellsChecked = static_cast<u32>(candidateCellKeys.size());
                        }
                        {
                            if (!canReuseCandidateCells)
                            {
                                ZoneScopedN("GrassBuildCandidateCellRange");
                                u32 cellsChecked = 0u;
                                BuildVisibleFoliageCellKeyListForEditor(
                                    *terrain,
                                    transform,
                                    activeRenderCameraPosition,
                                    true,
                                    candidateCellKeys,
                                    cellsChecked,
                                    &terrain->foliage.stats.vectorReallocations);
                                terrain->foliage.stats.grassCellsChecked = cellsChecked;
                            }
                        }
                        // Compute a quantised frustum-orientation hash; invalidate submission
                        // cache when the camera rotation changes enough to shift visible cells.
                        u64 currentFrustumOrientationHash = 14695981039346656037ull;
                        if (hasCameraFrustum && enableFrustumCulling)
                        {
                            for (int frustumPlaneIdx = 0; frustumPlaneIdx < 6; ++frustumPlaneIdx)
                            {
                                currentFrustumOrientationHash ^= static_cast<u64>(static_cast<u32>(static_cast<i32>(cameraFrustum.planes[frustumPlaneIdx].normal.x * 512.0f)));
                                currentFrustumOrientationHash *= 1099511628211ull;
                                currentFrustumOrientationHash ^= static_cast<u64>(static_cast<u32>(static_cast<i32>(cameraFrustum.planes[frustumPlaneIdx].normal.y * 512.0f)));
                                currentFrustumOrientationHash *= 1099511628211ull;
                                currentFrustumOrientationHash ^= static_cast<u64>(static_cast<u32>(static_cast<i32>(cameraFrustum.planes[frustumPlaneIdx].normal.z * 512.0f)));
                                currentFrustumOrientationHash *= 1099511628211ull;
                            }
                        }
                        const bool sameFrustumOrientation = (currentFrustumOrientationHash == grassVisibilityCache.lastFrustumVisibleHash);
                        const bool canReuseGrassSubmissions =
                            canReuseCandidateCells
                            && sameFrustumOrientation
                            && !terrain->foliage.grassSubmissionCache.dirty
                            && !grassSubmissionCache.draws.empty();
                        auto canBatchGrassDraws = [](const Render::BindlessMeshDrawDesc& lhs,
                                                     const Render::BindlessMeshDrawDesc& rhs) -> bool
                        {
                            return lhs.meshKey == rhs.meshKey
                                && lhs.sharedIndexBufferKey == rhs.sharedIndexBufferKey
                                && lhs.vertexStride == rhs.vertexStride
                                && lhs.indexElementSize == rhs.indexElementSize
                                && lhs.indexOffset == rhs.indexOffset
                                && lhs.indexCount == rhs.indexCount
                                && lhs.textureIndex == rhs.textureIndex
                                && lhs.materialType == rhs.materialType
                                && lhs.roughness == rhs.roughness
                                && lhs.specular == rhs.specular
                                && lhs.metallic == rhs.metallic
                                && lhs.twoSided == rhs.twoSided
                                && lhs.alphaType == rhs.alphaType
                                && lhs.alphaCutoff == rhs.alphaCutoff
                                && lhs.uvType == rhs.uvType
                                && lhs.uvTiling == rhs.uvTiling
                                && lhs.uvOffset == rhs.uvOffset
                                && lhs.uvScrollSpeed == rhs.uvScrollSpeed
                                && lhs.uvRotationSpeed == rhs.uvRotationSpeed
                                && lhs.emissiveColor == rhs.emissiveColor
                                && lhs.emissiveIntensity == rhs.emissiveIntensity
                                && lhs.emissiveTextureIndex == rhs.emissiveTextureIndex
                                && lhs.windEnabled == rhs.windEnabled
                                && lhs.windDistributionType == rhs.windDistributionType
                                && lhs.windAmplitude == rhs.windAmplitude
                                && lhs.windFrequency == rhs.windFrequency
                                && lhs.windStiffness == rhs.windStiffness
                                && lhs.windGustStrength == rhs.windGustStrength
                                && lhs.foliageGradientEnabled == rhs.foliageGradientEnabled
                                && lhs.foliageRootColor == rhs.foliageRootColor
                                && lhs.foliageTipColor == rhs.foliageTipColor
                                && lhs.foliageGradientStrength == rhs.foliageGradientStrength
                                && lhs.foliageAlbedoInfluence == rhs.foliageAlbedoInfluence
                                && lhs.grassRenderEnabled == rhs.grassRenderEnabled
                                && lhs.grassShaderAssetHigh == rhs.grassShaderAssetHigh
                                && lhs.grassShaderAssetLow == rhs.grassShaderAssetLow
                                && lhs.grassFloatCount == rhs.grassFloatCount
                                && lhs.grassVectorCount == rhs.grassVectorCount
                                && lhs.grassTextureCount == rhs.grassTextureCount
                                && lhs.castShadows == rhs.castShadows
                                && std::memcmp(lhs.grassFloatValues, rhs.grassFloatValues, sizeof(lhs.grassFloatValues)) == 0
                                && std::memcmp(lhs.grassVectorValues, rhs.grassVectorValues, sizeof(lhs.grassVectorValues)) == 0
                                && std::memcmp(lhs.grassTextureIndices, rhs.grassTextureIndices, sizeof(lhs.grassTextureIndices)) == 0;
                        };
                        auto submitGrassBatch = [&renderer](const std::vector<Render::BindlessMeshDrawDesc>& draws)
                        {
                            if (draws.empty())
                            {
                                return;
                            }

                            const Render::BindlessMeshDrawDesc& first = draws.front();
                            Render::GrassRenderBatchDesc batch{};
                            batch.meshKey = first.meshKey;
                            batch.vertexData = first.vertexData;
                            batch.indexData = first.indexData;
                            batch.vertexStride = first.vertexStride;
                            batch.indexElementSize = first.indexElementSize;
                            batch.sharedIndexBufferKey = first.sharedIndexBufferKey;
                            batch.textureIndex = first.textureIndex;
                            batch.baseColor = first.baseColor;
                            batch.materialType = first.materialType;
                            batch.roughness = first.roughness;
                            batch.specular = first.specular;
                            batch.metallic = first.metallic;
                            batch.twoSided = first.twoSided;
                            batch.alphaType = first.alphaType;
                            batch.alphaCutoff = first.alphaCutoff;
                            batch.uvType = first.uvType;
                            batch.uvTiling = first.uvTiling;
                            batch.uvOffset = first.uvOffset;
                            batch.uvScrollSpeed = first.uvScrollSpeed;
                            batch.uvRotationSpeed = first.uvRotationSpeed;
                            batch.emissiveColor = first.emissiveColor;
                            batch.emissiveIntensity = first.emissiveIntensity;
                            batch.emissiveTextureIndex = first.emissiveTextureIndex;
                            batch.windEnabled = first.windEnabled;
                            batch.windDistributionType = first.windDistributionType;
                            batch.windAmplitude = first.windAmplitude;
                            batch.windFrequency = first.windFrequency;
                            batch.windStiffness = first.windStiffness;
                            batch.windGustStrength = first.windGustStrength;
                            batch.foliageGradientEnabled = first.foliageGradientEnabled;
                            batch.foliageRootColor = first.foliageRootColor;
                            batch.foliageTipColor = first.foliageTipColor;
                            batch.foliageGradientStrength = first.foliageGradientStrength;
                            batch.foliageAlbedoInfluence = first.foliageAlbedoInfluence;
                            batch.grassShaderAssetHigh = first.grassShaderAssetHigh;
                            batch.grassShaderAssetLow = first.grassShaderAssetLow;
                            batch.grassFloatCount = first.grassFloatCount;
                            std::memcpy(batch.grassFloatValues, first.grassFloatValues, sizeof(batch.grassFloatValues));
                            batch.grassVectorCount = first.grassVectorCount;
                            std::memcpy(batch.grassVectorValues, first.grassVectorValues, sizeof(batch.grassVectorValues));
                            batch.grassTextureCount = first.grassTextureCount;
                            std::memcpy(batch.grassTextureIndices, first.grassTextureIndices, sizeof(batch.grassTextureIndices));
                            batch.indexCount = first.indexCount;
                            batch.firstIndex = first.indexOffset;
                            batch.vertexOffset = 0;
                            batch.castShadows = first.castShadows;
                            std::vector<Mat4x4> batchInstances{};
                            batchInstances.reserve(draws.size());
                            for (const Render::BindlessMeshDrawDesc& draw : draws)
                            {
                                batchInstances.push_back(draw.model);
                            }
                            batch.instances = Span<const Mat4x4>(batchInstances.data(), batchInstances.size());
                            renderer.SubmitGrassBatch(batch);
                        };
                        std::vector<Render::BindlessMeshDrawDesc> queuedGrassDraws{};
                        queuedGrassDraws.reserve(256);
                        const auto foliageSubmissionStart = std::chrono::high_resolution_clock::now();
                        if (canReuseGrassSubmissions)
                        {
                            ZoneScopedN("GrassSubmitCachedGroups");
                            for (const Render::BindlessMeshDrawDesc& cachedDraw : grassSubmissionCache.draws)
                            {
                                if (!queuedGrassDraws.empty() && !canBatchGrassDraws(queuedGrassDraws.back(), cachedDraw))
                                {
                                    submitGrassBatch(queuedGrassDraws);
                                    queuedGrassDraws.clear();
                                }
                                queuedGrassDraws.push_back(cachedDraw);
                            }
                            if (!queuedGrassDraws.empty())
                            {
                                submitGrassBatch(queuedGrassDraws);
                                queuedGrassDraws.clear();
                            }

                            terrain->foliage.stats.visibleGrassCells = grassSubmissionCache.visibleGrassCells;
                            terrain->foliage.stats.grassDrawCalls = grassSubmissionCache.grassDrawCalls;
                            terrain->foliage.stats.grassIndirectDrawCalls = grassSubmissionCache.grassDrawCalls;
                            terrain->foliage.stats.grassBatchesSubmitted = grassSubmissionCache.grassBatchesSubmitted;
                            terrain->foliage.stats.visibleGrassInstances = grassSubmissionCache.grassInstancesSubmitted;
                            terrain->foliage.stats.submittedInstances += grassSubmissionCache.grassInstancesSubmitted;

                            foliageVisibleInstances += grassSubmissionCache.grassInstancesSubmitted;
                            terrainVisibleInstances += grassSubmissionCache.grassInstancesSubmitted;
                            grassInstancesSubmitted += grassSubmissionCache.grassInstancesSubmitted;
                            foliageDrawCalls += grassSubmissionCache.grassDrawCalls;
                            terrainFoliageDrawCalls += grassSubmissionCache.grassDrawCalls;
                            foliageShadowDrawCalls += grassSubmissionCache.grassShadowDrawCalls;
                            grassShadowDrawCalls += grassSubmissionCache.grassShadowDrawCalls;
                            terrainFoliageShadowDrawCalls += grassSubmissionCache.grassShadowDrawCalls;
                            terrainGrassShadowDrawCalls += grassSubmissionCache.grassShadowDrawCalls;
                        }
                        {
                            ZoneScopedN("GrassCellFrustumTests");
                            for (const Scene::FoliageCellKey& cellKey : candidateCellKeys)
                            {
                            auto cellIt = terrain->foliage.cells.find(cellKey);
                            if (cellIt == terrain->foliage.cells.end())
                            {
                                continue;
                            }
                            Scene::FoliageCell& cell = cellIt->second;
                            cell.visible = false;
                            if (cell.instanceIds.empty())
                            {
                                continue;
                            }

                            if (cell.bounds.IsValid())
                            {
                                const bool isTreeCell = IsTreeFoliageCellKey(cellKey);
                                const f32 cellCullDistance = isTreeCell ? treeMaxCullDistance : grassMaxCullDistance;
                                if (cellCullDistance > 0.0f)
                                {
                                    const Vec3 worldCenter = transform.worldMatrix.TransformPoint(cell.bounds.Center());
                                    const Vec3 worldScale = transform.worldMatrix.GetScale();
                                    const f32 maxWorldScale = std::max(
                                        std::max(std::abs(worldScale.x), std::abs(worldScale.y)),
                                        std::max(std::abs(worldScale.z), 0.001f));
                                    const f32 worldRadius = cell.bounds.Extents().Length() * maxWorldScale;
                                    const f32 maxDistance = cellCullDistance + worldRadius;
                                    const Vec3 toCamera = worldCenter - activeRenderCameraPosition;
                                    if (toCamera.LengthSquared() > (maxDistance * maxDistance))
                                    {
                                        terrain->foliage.stats.skippedByCellCulling += static_cast<u32>(cell.instanceIds.size());
                                        terrainCulledInstances += static_cast<u32>(cell.instanceIds.size());
                                        continue;
                                    }
                                }
                            }

                            if (cell.bounds.IsValid()
                                && !IsSubMeshVisibleInFrustum(
                                    cameraFrustum,
                                    hasCameraFrustum,
                                    enableFrustumCulling,
                                    cell.bounds,
                                    transform.worldMatrix))
                            {
                                terrain->foliage.stats.skippedByCellCulling += static_cast<u32>(cell.instanceIds.size());
                                terrainCulledInstances += static_cast<u32>(cell.instanceIds.size());
                                continue;
                            }

                            cell.visible = true;
                            ++terrain->foliage.stats.visibleCells;
                            visibleCellKeys.push_back(cellKey);

                            if (cell.dirty)
                            {
                                Scene::RebuildFoliageCellBatches(*terrain, cellKey);
                            }

                            bool cellContainsGrass = false;
                            for (const auto& [batchKey, batch] : cell.batches)
                            {
                                (void)batch;
                                if (batchKey.renderType == Scene::FoliageRenderType::Grass)
                                {
                                    cellContainsGrass = true;
                                    break;
                                }
                            }
                            if (cellContainsGrass)
                            {
                                ++terrain->foliage.stats.visibleGrassCells;
                            }

                            for (auto& [batchKey, batch] : cell.batches)
                            {
                                (void)batchKey;
                                if (!batch.key.mesh.IsValid() || batch.instanceIds.empty() || m_assetManager == nullptr)
                                {
                                    continue;
                                }

                                ++foliageBatches;
                                ++terrainFoliageBatches;

                                const usize typeIndex = static_cast<usize>(batch.key.foliageTypeIndex);
                                if (typeIndex >= terrain->foliage.foliageTypes.size())
                                {
                                    continue;
                                }

                                const Scene::FoliageType& foliageType = terrain->foliage.foliageTypes[typeIndex];
                                if (!foliageType.enabled)
                                {
                                    continue;
                                }
                                const bool isGrassRenderType = (foliageType.renderType == Scene::FoliageRenderType::Grass);
                                if (isGrassRenderType && canReuseGrassSubmissions)
                                {
                                    continue;
                                }
                                if (isGrassRenderType)
                                {
                                    ++terrain->foliage.stats.grassBatchesSubmitted;
                                }

                                if (cell.bounds.IsValid())
                                {
                                    ZoneScopedN("Grass distance culling");
                                    const Vec3 cellCenterWorld = transform.worldMatrix.TransformPoint(cell.bounds.Center());
                                    const Vec3 toCamera = cellCenterWorld - activeRenderCameraPosition;
                                    const f32 cullEndDistance = std::max(foliageType.cullEndDistance, 0.0f);
                                    if (cullEndDistance > 0.0f
                                        && toCamera.LengthSquared() > (cullEndDistance * cullEndDistance))
                                    {
                                        terrain->foliage.stats.skippedByCellCulling += static_cast<u32>(batch.instanceIds.size());
                                        if (isGrassRenderType)
                                        {
                                            grassInstancesSkippedByCellCulling += static_cast<u32>(batch.instanceIds.size());
                                        }
                                        terrainCulledInstances += static_cast<u32>(batch.instanceIds.size());
                                        continue;
                                    }
                                }

                                const auto runtimeHandle = m_assetManager->GetAsset<Asset::GenaRuntimeAssetTag>(batch.key.mesh);
                                const Asset::AssetHandleBase foliageHandle = runtimeHandle.ToBase();
                                if (!foliageHandle.IsValid())
                                {
                                    continue;
                                }

                                const u64 foliageMeshKey = BuildAssetKey(batch.key.mesh);
                                Asset::GenaMeshView foliageMeshView{};
                                bool foliageMeshValid = false;
                                const auto cachedMeshView = s_meshViewCache.find(foliageMeshKey);
                                if (cachedMeshView != s_meshViewCache.end())
                                {
                                    foliageMeshView = cachedMeshView->second.mesh;
                                    foliageMeshValid = cachedMeshView->second.valid;
                                }

                                if (!foliageMeshValid)
                                {
                                    const auto stateResult = m_ctx->assetRegistry->GetState(foliageHandle);
                                    if (stateResult.IsOk() && stateResult.Value() == Asset::AssetLoadState::Loaded)
                                    {
                                        const auto dataResult = m_ctx->assetRegistry->GetBinaryData(foliageHandle);
                                        if (dataResult.IsOk())
                                        {
                                            const Span<const u8> data = dataResult.Value();
                                            if (data.Data() != nullptr && data.Size() > 0)
                                            {
                                                CachedMeshView cached{};
                                                cached.ownedBytes.assign(data.Data(), data.Data() + data.Size());
                                                if (TryParseMeshViewFromOwnedBytes(cached.ownedBytes, cached.mesh, cached.valid))
                                                {
                                                    foliageMeshView = cached.mesh;
                                                    foliageMeshValid = true;
                                                    s_meshViewCache.insert_or_assign(foliageMeshKey, std::move(cached));
                                                }
                                            }
                                        }
                                    }
                                }

                                if (!foliageMeshValid || foliageMeshView.indexCount == 0)
                                {
                                    continue;
                                }

                                if (batch.dirty)
                                {
                                    ZoneScopedN("GrassInstanceBufferUploads");
                                    ++terrainInstanceUploads;
                                    batch.uploadRevision += 1u;
                                    batch.dirty = false;
                                    const u64 uploadBytes = sizeof(Scene::FoliageInstance) * static_cast<u64>(batch.instanceIndices.size());
                                    terrain->foliage.stats.uploadBytes += uploadBytes;
                                    terrain->foliage.stats.descriptorUpdates += 1u;
                                    if (batch.key.renderType == Scene::FoliageRenderType::Grass)
                                    {
                                        ++terrain->foliage.stats.grassInstanceBufferUploads;
                                        terrain->foliage.stats.grassUploadBytes += uploadBytes;
                                        terrain->foliage.grassSubmissionCache.dirty = true;
                                    }
                                }

                                const u32 subMeshCount = foliageMeshView.subMeshCount > 0 ? foliageMeshView.subMeshCount : 1u;
                                Scene::MeshComponent foliageMesh{};
                                foliageMesh.meshAssetId = batch.key.mesh;
                                foliageMesh.materialSlots = batch.key.materialSlots;
                                foliageMesh.materialAssetId = batch.key.material;

                                struct SubMeshPrep
                                {
                                    u32 indexOffset = 0u;
                                    u32 indexCount = 0u;
                                    u32 importedSlotIndex = Render::BindlessMeshDrawDesc::kMaxGrassFloatParameters;
                                    Asset::AssetID slotMaterialAssetId = Asset::AssetID::Invalid();
                                    AABB localBounds{};
                                    bool hasLocalBounds = false;
                                    bool materialResolved = false;
                                    u32 albedoTextureIndex = 0u;
                                    u32 emissiveTextureIndex = 0u;
                                    Scene::MaterialComponent resolvedMaterial{};
                                    Render::BindlessMeshDrawDesc templateDraw{};
                                };
                                static thread_local std::vector<SubMeshPrep> s_subMeshPrepScratch{};
                                ReserveWithDoubling(
                                    s_subMeshPrepScratch,
                                    subMeshCount,
                                    &terrain->foliage.stats.vectorReallocations);
                                s_subMeshPrepScratch.resize(subMeshCount);
                                for (u32 subMeshIndex = 0u; subMeshIndex < subMeshCount; ++subMeshIndex)
                                {
                                    SubMeshPrep& prep = s_subMeshPrepScratch[subMeshIndex];
                                    if (foliageMeshView.subMeshCount > 0)
                                    {
                                        const Asset::GenaMeshSubMesh subMesh = foliageMeshView.GetSubMesh(subMeshIndex);
                                        prep.indexOffset = subMesh.indexOffset;
                                        prep.indexCount = subMesh.indexCount;
                                        prep.importedSlotIndex = subMesh.materialIndex;
                                    }
                                    else
                                    {
                                        prep.indexOffset = 0u;
                                        prep.indexCount = foliageMeshView.indexCount;
                                    }

                                    prep.slotMaterialAssetId = ResolveFoliageSubMeshMaterialSlot(
                                        foliageMesh.materialSlots,
                                        prep.importedSlotIndex,
                                        Render::BindlessMeshDrawDesc::kMaxGrassFloatParameters,
                                        subMeshIndex,
                                        subMeshCount);

                                    if (foliageMeshView.subMeshCount > 0 && foliageMeshView.HasSubMeshBounds())
                                    {
                                        prep.localBounds = foliageMeshView.GetSubMeshBounds(subMeshIndex);
                                        prep.hasLocalBounds = prep.localBounds.IsValid();
                                    }
                                    else
                                    {
                                        prep.hasLocalBounds = ComputeIndexRangeLocalBounds(
                                            foliageMeshView,
                                            prep.indexOffset,
                                            prep.indexCount,
                                            prep.localBounds);
                                    }

                                    if (!viewportWireframeDebug)
                                    {
                                        const Runtime::MaterialResolveRequest materialRequest{
                                            foliageMesh.meshAssetId,
                                            foliageMesh.materialAssetId,
                                            prep.slotMaterialAssetId,
                                            prep.importedSlotIndex,
                                            nullptr,
                                            nullptr};
                                        if (m_materialResolver.TryResolveEffectiveMaterial(materialRequest, prep.resolvedMaterial))
                                        {
                                            prep.albedoTextureIndex = ResolveMaterialTextureIndex(prep.resolvedMaterial, renderer);
                                            prep.emissiveTextureIndex = ResolveEmissiveTextureIndex(prep.resolvedMaterial, renderer);
                                            prep.materialResolved = true;
                                        }
                                    }
                                }

                                u32 grassTextureIndices[Render::BindlessMeshDrawDesc::kMaxGrassTextureParameters] = {};
                                std::fill(
                                    grassTextureIndices,
                                    grassTextureIndices + Render::BindlessMeshDrawDesc::kMaxGrassTextureParameters,
                                    Genesis::kInvalidIndex);
                                for (u32 textureIndex = 0u;
                                     textureIndex < batch.grassTextureCount
                                        && textureIndex < Render::BindlessMeshDrawDesc::kMaxGrassTextureParameters;
                                     ++textureIndex)
                                {
                                    const Asset::AssetID textureAssetId = batch.grassTextureValues[textureIndex];
                                    u32 resolvedTextureIndex = 0u;
                                    if (textureAssetId.IsValid()
                                        && m_materialResolver.TryResolveTextureIndex(textureAssetId, renderer, resolvedTextureIndex))
                                    {
                                        grassTextureIndices[textureIndex] = resolvedTextureIndex;
                                    }
                                }

                                GEN_ASSERT(
                                    isGrassRenderType == (batch.key.renderType == Scene::FoliageRenderType::Grass),
                                    "Foliage type render mode must match batch render type.");
                                const u32 grassShaderAssetHigh = static_cast<u32>(batch.key.shader.high & 0xFFFFFFFFull);
                                const u32 grassShaderAssetLow = static_cast<u32>(batch.key.shader.low & 0xFFFFFFFFull);
                                const u32 grassFloatCount = std::min(batch.grassFloatCount, Render::BindlessMeshDrawDesc::kMaxGrassFloatParameters);
                                const u32 grassVectorCount = std::min(batch.grassVectorCount, Render::BindlessMeshDrawDesc::kMaxGrassVectorParameters);
                                const u32 grassTextureCount = std::min(batch.grassTextureCount, Render::BindlessMeshDrawDesc::kMaxGrassTextureParameters);

                                for (u32 subMeshIndex = 0u; subMeshIndex < subMeshCount; ++subMeshIndex)
                                {
                                    SubMeshPrep& prep = s_subMeshPrepScratch[subMeshIndex];
                                    prep.templateDraw = {};
                                    prep.templateDraw.meshKey = foliageMeshKey;
                                    prep.templateDraw.vertexData = foliageMeshView.vertexData;
                                    prep.templateDraw.indexData = foliageMeshView.indexData;
                                    prep.templateDraw.vertexStride = foliageMeshView.vertexStride;
                                    prep.templateDraw.indexElementSize = foliageMeshView.indexElementSize;
                                    prep.templateDraw.castShadows = batch.key.castShadows;
                                    prep.templateDraw.isFoliage = true;
                                    prep.templateDraw.textureIndex = 0u;
                                    prep.templateDraw.baseColor = Vec4::One();
                                    prep.templateDraw.indexOffset = prep.indexOffset;
                                    prep.templateDraw.indexCount = prep.indexCount;

                                    if (viewportWireframeDebug)
                                    {
                                        prep.templateDraw.debugDrawMode = Render::BindlessMeshDrawDesc::DebugDrawMode::Wireframe;
                                        prep.templateDraw.materialType = Render::BindlessMeshDrawDesc::MaterialType::Unlit;
                                        prep.templateDraw.textureIndex = 0u;
                                        prep.templateDraw.baseColor = Vec4(0.08f, 0.92f, 0.72f, 1.0f);
                                        prep.templateDraw.roughness = 1.0f;
                                        prep.templateDraw.metallic = 0.0f;
                                        prep.templateDraw.alphaType = Render::BindlessMeshDrawDesc::AlphaType::Opaque;
                                    }
                                    else if (prep.materialResolved)
                                    {
                                        Runtime::MaterialResolver::ApplyMaterialToDraw(
                                            prep.resolvedMaterial,
                                            prep.albedoTextureIndex,
                                            prep.emissiveTextureIndex,
                                            prep.templateDraw);
                                    }

                                    prep.templateDraw.grassRenderEnabled = isGrassRenderType;
                                    prep.templateDraw.grassShaderAssetHigh = grassShaderAssetHigh;
                                    prep.templateDraw.grassShaderAssetLow = grassShaderAssetLow;
                                    prep.templateDraw.grassFloatCount = grassFloatCount;
                                    std::memcpy(
                                        prep.templateDraw.grassFloatValues,
                                        batch.grassFloatValues.data(),
                                        sizeof(prep.templateDraw.grassFloatValues));
                                    prep.templateDraw.grassVectorCount = grassVectorCount;
                                    for (u32 i = 0u; i < Render::BindlessMeshDrawDesc::kMaxGrassVectorParameters; ++i)
                                    {
                                        const glm::vec4 value = batch.grassVectorValues[i];
                                        prep.templateDraw.grassVectorValues[i] = Vec4(value.x, value.y, value.z, value.w);
                                    }
                                    prep.templateDraw.grassTextureCount = grassTextureCount;
                                    std::memcpy(
                                        prep.templateDraw.grassTextureIndices,
                                        grassTextureIndices,
                                        sizeof(prep.templateDraw.grassTextureIndices));
                                }

                                static thread_local std::vector<u8> s_subMeshSubmittedScratch{};
                                static thread_local std::vector<u8> s_subMeshShadowSubmittedScratch{};
                                ReserveWithDoubling(
                                    s_subMeshSubmittedScratch,
                                    subMeshCount,
                                    &terrain->foliage.stats.vectorReallocations);
                                ReserveWithDoubling(
                                    s_subMeshShadowSubmittedScratch,
                                    subMeshCount,
                                    &terrain->foliage.stats.vectorReallocations);
                                s_subMeshSubmittedScratch.assign(subMeshCount, 0u);
                                s_subMeshShadowSubmittedScratch.assign(subMeshCount, 0u);

                                for (const u32 instanceIndex : batch.instanceIndices)
                                {
                                    if (instanceIndex >= terrain->foliage.instances.size())
                                    {
                                        continue;
                                    }

                                    const Scene::FoliageInstance& instance = terrain->foliage.instances[instanceIndex];
                                    const Vec3 localPosition(instance.position.x, instance.position.y, instance.position.z);
                                    const Vec3 localScale(instance.scale.x, instance.scale.y, instance.scale.z);
                                    const Mat4x4 localModel = Mat4x4::TRS(localPosition, Quat(instance.rotation), localScale);
                                    const Mat4x4 foliageModel = transform.worldMatrix * localModel;

                                    bool instanceSubmitted = false;
                                    bool instanceShadowSubmitted = false;
                                    for (u32 subMeshIndex = 0u; subMeshIndex < subMeshCount; ++subMeshIndex)
                                    {
                                        const SubMeshPrep& prep = s_subMeshPrepScratch[subMeshIndex];
                                        if (!isGrassRenderType
                                            && prep.hasLocalBounds
                                            && !IsSubMeshVisibleInFrustum(
                                                cameraFrustum,
                                                hasCameraFrustum,
                                                enableFrustumCulling,
                                                prep.localBounds,
                                                foliageModel))
                                        {
                                            continue;
                                        }

                                        Render::BindlessMeshDrawDesc draw = prep.templateDraw;
                                        draw.model = foliageModel;

                                        if (isGrassRenderType)
                                        {
                                            if (!queuedGrassDraws.empty() && !canBatchGrassDraws(queuedGrassDraws.back(), draw))
                                            {
                                                submitGrassBatch(queuedGrassDraws);
                                                queuedGrassDraws.clear();
                                            }
                                            queuedGrassDraws.push_back(draw);
                                        }
                                        else
                                        {
                                            renderer.SubmitBindlessFoliageDraw(draw);
                                        }
                                        if (isGrassRenderType && !canReuseGrassSubmissions)
                                        {
                                            rebuiltGrassDraws.push_back(draw);
                                        }
                                        instanceSubmitted = true;
                                        s_subMeshSubmittedScratch[subMeshIndex] = 1u;
                                        if (draw.castShadows)
                                        {
                                            instanceShadowSubmitted = true;
                                            s_subMeshShadowSubmittedScratch[subMeshIndex] = 1u;
                                        }

                                        if (viewportEdgedFacesDebug && !viewportWireframeDebug && !isGrassRenderType)
                                        {
                                            Render::BindlessMeshDrawDesc overlayDraw = draw;
                                            overlayDraw.debugDrawMode = Render::BindlessMeshDrawDesc::DebugDrawMode::Wireframe;
                                            overlayDraw.materialType = Render::BindlessMeshDrawDesc::MaterialType::Unlit;
                                            overlayDraw.textureIndex = 0u;
                                            overlayDraw.baseColor = Vec4(0.02f, 0.02f, 0.02f, 1.0f);
                                            overlayDraw.roughness = 1.0f;
                                            overlayDraw.metallic = 0.0f;
                                            overlayDraw.alphaType = Render::BindlessMeshDrawDesc::AlphaType::Opaque;
                                            overlayDraw.castShadows = false;
                                            renderer.SubmitBindlessFoliageDraw(overlayDraw);
                                        }
                                    }

                                    if (instanceSubmitted)
                                    {
                                        ++foliageVisibleInstances;
                                        ++terrainVisibleInstances;
                                        ++terrain->foliage.stats.submittedInstances;
                                        if (foliageType.renderType == Scene::FoliageRenderType::Grass)
                                        {
                                            ++terrain->foliage.stats.visibleGrassInstances;
                                            ++grassInstancesSubmitted;
                                        }
                                    }
                                    else
                                    {
                                        ++foliageCulledInstances;
                                        ++terrainCulledInstances;
                                    }

                                    if (instanceShadowSubmitted)
                                    {
                                        ++shadowCastingFoliageInstances;
                                        ++terrainShadowCastingInstances;
                                    }
                                }

                                for (u32 subMeshIndex = 0u; subMeshIndex < subMeshCount; ++subMeshIndex)
                                {
                                    if (s_subMeshSubmittedScratch[subMeshIndex] != 0u)
                                    {
                                        ++foliageDrawCalls;
                                        ++terrainFoliageDrawCalls;
                                        ++terrain->foliage.stats.materialBinds;
                                        if (isGrassRenderType)
                                        {
                                            ++terrain->foliage.stats.grassDrawCalls;
                                            ++terrain->foliage.stats.grassIndirectDrawCalls;
                                            ++terrain->foliage.stats.shaderBinds;
                                        }
                                    }

                                    if (s_subMeshShadowSubmittedScratch[subMeshIndex] != 0u)
                                    {
                                        ++foliageShadowDrawCalls;
                                        ++terrainFoliageShadowDrawCalls;
                                        if (isGrassRenderType)
                                        {
                                            ++grassShadowDrawCalls;
                                            ++terrainGrassShadowDrawCalls;
                                        }
                                    }
                                }
                            }
                            }
                        }
                        if (!queuedGrassDraws.empty())
                        {
                            submitGrassBatch(queuedGrassDraws);
                            queuedGrassDraws.clear();
                        }
                        const auto foliageSubmissionEnd = std::chrono::high_resolution_clock::now();
                        terrain->foliage.stats.submissionCpuMs += static_cast<f32>(
                            std::chrono::duration<double, std::milli>(foliageSubmissionEnd - foliageSubmissionStart).count());

                        if (!canReuseCandidateCells)
                        {
                            ZoneScopedN("GrassCandidateCellCacheUpdate");
                            grassVisibilityCache.candidateCells = candidateCellKeys;
                            grassVisibilityCache.lastCameraCell = currentGrassVisibilityCell;
                            grassVisibilityCache.lastCullDistance = grassMaxCullDistance;
                            grassVisibilityCache.dirty = false;
                            terrain->foliage.grassSubmissionCache.dirty = true;
                        }
                        grassVisibilityCache.lastFrustumVisibleHash = currentFrustumOrientationHash;

                        if (!canReuseGrassSubmissions)
                        {
                            ZoneScopedN("GrassSubmissionCacheBuild");
                            grassSubmissionCache.draws = rebuiltGrassDraws;
                            grassSubmissionCache.visibleGrassCells = terrain->foliage.stats.visibleGrassCells;
                            grassSubmissionCache.grassCellsChecked = terrain->foliage.stats.grassCellsChecked;
                            grassSubmissionCache.grassDrawCalls = terrain->foliage.stats.grassDrawCalls;
                            grassSubmissionCache.grassBatchesSubmitted = terrain->foliage.stats.grassBatchesSubmitted;
                            grassSubmissionCache.grassInstancesSubmitted = terrain->foliage.stats.visibleGrassInstances;
                            grassSubmissionCache.grassShadowDrawCalls = terrain->foliage.stats.grassShadowDrawCalls;
                            terrain->foliage.grassSubmissionCache.dirty = false;
                        }

                        {
                            ZoneScopedN("Grass debug stats collection");
                            foliageInstanceBufferUploads += terrainInstanceUploads;
                            terrain->foliage.stats.totalCells = static_cast<u32>(terrain->foliage.cells.size());
                        terrain->foliage.stats.dirtyCells = static_cast<u32>(terrain->foliage.dirtyCellSet.size());
                        terrain->foliage.stats.visibleInstances = terrainVisibleInstances;
                        terrain->foliage.stats.culledInstances = terrainCulledInstances;
                        terrain->foliage.stats.foliageDrawCalls = terrainFoliageDrawCalls;
                        terrain->foliage.stats.foliageBatches = terrainFoliageBatches;
                        terrain->foliage.stats.totalBatches = terrainFoliageBatches;
                        terrain->foliage.stats.shadowCastingInstances = terrainShadowCastingInstances;
                        terrain->foliage.stats.foliageShadowDrawCalls = terrainFoliageShadowDrawCalls;
                        terrain->foliage.stats.grassShadowDrawCalls = terrainGrassShadowDrawCalls;
                        terrain->foliage.stats.instanceBufferUploads = terrainInstanceUploads;
                        terrain->foliage.stats.grassSortingCount = 0u;
                        foliageCellsTotal += terrain->foliage.stats.totalCells;
                        grassCellsTotal += terrain->foliage.stats.grassCellsTotal;
                        foliageCellsVisible += terrain->foliage.stats.visibleCells;
                        grassCellsVisible += terrain->foliage.stats.visibleGrassCells;
                        grassCellsChecked += terrain->foliage.stats.grassCellsChecked;
                        dirtyFoliageCells += terrain->foliage.stats.dirtyCells;
                        foliageCellBatchesRebuilt += terrain->foliage.stats.rebuiltCellBatches;
                        grassCellBatchesRebuilt += terrain->foliage.stats.rebuiltGrassBatches;
                        visibleGrassInstances += terrain->foliage.stats.visibleGrassInstances;
                        grassInstanceBufferUploads += terrain->foliage.stats.grassInstanceBufferUploads;
                        foliageUploadBytes += terrain->foliage.stats.uploadBytes;
                        grassUploadBytes += terrain->foliage.stats.grassUploadBytes;
                        foliageVectorReallocations += terrain->foliage.stats.vectorReallocations;
                        foliageDescriptorUpdates += terrain->foliage.stats.descriptorUpdates;
                        foliageMaterialBinds += terrain->foliage.stats.materialBinds;
                        foliageShaderBinds += terrain->foliage.stats.shaderBinds;
                        grassSortingCount += terrain->foliage.stats.grassSortingCount;
                        grassCollisionRegistrations += terrain->foliage.stats.grassCollisionRegistrations;
                        grassRaycastRegistrations += terrain->foliage.stats.grassRaycastRegistrations;
                        grassDebugRowsDrawn += terrain->foliage.stats.grassDebugRowsDrawn;
                        foliageCellCullCpuMs += terrain->foliage.stats.cellCullCpuMs;
                        foliageBatchRebuildCpuMs += terrain->foliage.stats.batchRebuildCpuMs;
                        foliageInstanceUploadCpuMs += terrain->foliage.stats.instanceUploadCpuMs;
                        foliageSubmissionCpuMs += terrain->foliage.stats.submissionCpuMs;
                        foliagePaintingCpuMs += terrain->foliage.stats.paintingCpuMs;
                        foliageEraseQueryCpuMs += terrain->foliage.stats.eraseQueryCpuMs;
                        }
                    }
#endif

                    {
                        float frustumPlanes[6][4] = {};
                        if (hasCameraFrustum)
                        {
                            for (int p = 0; p < 6; ++p)
                            {
                                const auto& plane = cameraFrustum.planes[p];
                                frustumPlanes[p][0] = plane.normal.x;
                                frustumPlanes[p][1] = plane.normal.y;
                                frustumPlanes[p][2] = plane.normal.z;
                                frustumPlanes[p][3] = plane.distance;
                            }
                        }
                        const glm::vec3 cameraPos(activeRenderCameraPosition.x, activeRenderCameraPosition.y, activeRenderCameraPosition.z);
                        Scene::UpdateProceduralGrassTiles(
                            *terrain,
                            entity,
                            m_ctx->jobSystem,
                            transform.worldMatrix,
                            cameraPos,
                            frustumPlanes,
                            hasCameraFrustum);

                        if (m_foliageEditorState.showGrassRenderChunks)
                        {
                            static const Vec4 kVisibleLodColors[] =
                            {
                                Vec4(0.18f, 0.90f, 0.48f, 1.0f),
                                Vec4(0.28f, 0.72f, 0.96f, 1.0f),
                                Vec4(0.96f, 0.78f, 0.22f, 1.0f),
                                Vec4(0.96f, 0.48f, 0.24f, 1.0f)
                            };

                            for (u32 typeIndex = 0u; typeIndex < static_cast<u32>(terrain->foliage.foliageTypes.size()); ++typeIndex)
                            {
                                const auto gpuTypeIt = terrain->foliage.proceduralGpuTypes.find(typeIndex);
                                if (gpuTypeIt == terrain->foliage.proceduralGpuTypes.end())
                                {
                                    continue;
                                }

                                const Scene::FoliageType& foliageType = terrain->foliage.foliageTypes[typeIndex];
                                if (!Scene::IsProceduralGrassRenderType(foliageType.renderType))
                                {
                                    continue;
                                }

                                for (const Scene::ProceduralGrassRenderChunk& chunk : gpuTypeIt->second.renderChunks)
                                {
                                    Vec4 chunkColor(0.96f, 0.28f, 0.28f, 1.0f);
                                    if (chunk.toggledActiveThisFrame)
                                    {
                                        chunkColor = Vec4(0.42f, 1.0f, 0.92f, 1.0f);
                                    }
                                    else if (chunk.toggledInactiveThisFrame)
                                    {
                                        chunkColor = Vec4(1.0f, 0.36f, 0.70f, 1.0f);
                                    }
                                    else if (chunk.visible)
                                    {
                                        const usize colorIndex = std::min<usize>(
                                            static_cast<usize>(std::max(chunk.selectedLOD, 0)),
                                            std::size(kVisibleLodColors) - 1u);
                                        chunkColor = kVisibleLodColors[colorIndex];
                                    }
                                    else if (chunk.active)
                                    {
                                        chunkColor = Vec4(0.50f, 0.58f, 0.64f, 1.0f);
                                    }
                                    else if (!chunk.insideFrustum)
                                    {
                                        chunkColor = Vec4(0.95f, 0.70f, 0.18f, 1.0f);
                                    }

                                    const AABB& debugBounds = chunk.expandedWorldBounds.IsValid()
                                        ? chunk.expandedWorldBounds
                                        : chunk.worldBounds;
                                    const Vec3 center = debugBounds.Center();
                                    const Vec3 size = debugBounds.Size();
                                    renderer.SubmitEditorBoundsDraw(Render::EditorBoundsDrawDesc{
                                        .transform = Mat4x4::TRS(center, Quat::Identity(), size),
                                        .color = Vec3(chunkColor.x, chunkColor.y, chunkColor.z) });
                                }
                            }
                        }

                        const auto proceduralSubmitStart = std::chrono::high_resolution_clock::now();
                        u32 proceduralSubmittedInstances = 0;
                        u32 proceduralDrawCalls = 0;
                        u32 proceduralInstancedDrawCalls = 0;
                        u32 proceduralRenderGroups = 0;
                        u64 proceduralUploadBytes = 0ull;
                        const u64 terrainTransformHash = BuildMatrixHash(transform.worldMatrix);
                        terrain->foliage.stats.proceduralInstanceBufferUploads = 0;
                        const bool useGpuGrassGeneration =
                            terrain->foliage.grassGenerationMode == Scene::GrassGenerationMode::GPUCompute;
                        if (useGpuGrassGeneration)
                        {
                            auto uploadHeightTextureIfNeeded = [&]()
                            {
                                if (terrain->heightResolution == 0u || terrain->heightData.empty())
                                {
                                    return;
                                }

                                if (terrain->heightmapGpuTextureRevision == terrain->foliage.terrainHeightRevision
                                    && terrain->heightmapGpuTexture.IsValid())
                                {
                                    return;
                                }

                                const u32 res = terrain->heightResolution;
                                const usize texelCount = static_cast<usize>(res) * static_cast<usize>(res);
                                if (terrain->heightData.size() < texelCount)
                                {
                                    return;
                                }

                                std::vector<i16> pixels(texelCount, 0);
                                for (usize texelIndex = 0u; texelIndex < texelCount; ++texelIndex)
                                {
                                    const f32 signedHeight = std::clamp(terrain->heightData[texelIndex], -1.0f, 1.0f);
                                    i32 encoded = static_cast<i32>(std::round(signedHeight * 32767.0f));
                                    if (signedHeight <= -1.0f)
                                    {
                                        encoded = -32768;
                                    }
                                    pixels[texelIndex] = static_cast<i16>(std::clamp(encoded, -32768, 32767));
                                }

                                bool uploaded = false;
                                if (!terrain->heightmapGpuTexture.IsValid())
                                {
                                    u32 textureIndex = 0u;
                                    uploaded = renderer.RegisterRuntimeTextureR16Snorm(
                                        Span<const i16>(pixels.data(), pixels.size()),
                                        res,
                                        res,
                                        textureIndex);
                                    if (uploaded)
                                    {
                                        terrain->heightmapGpuTexture = Asset::AssetHandleBase{ textureIndex, 1u };
                                    }
                                }
                                else
                                {
                                    uploaded = renderer.UpdateRuntimeTextureR16Snorm(
                                        terrain->heightmapGpuTexture.index,
                                        Span<const i16>(pixels.data(), pixels.size()),
                                        res,
                                        res);
                                }

                                if (uploaded)
                                {
                                    terrain->heightmapGpuTextureRevision = terrain->foliage.terrainHeightRevision;
                                }
                            };

                            auto uploadMaskTextureIfNeeded = [&](Scene::FoliageType& foliageType,
                                                                 bool uploadInclusionMask,
                                                                 Scene::ProceduralGrassGpuTypeState& gpuTypeState)
                            {
                                std::vector<float>& maskData = uploadInclusionMask
                                    ? foliageType.proceduralInclusionMask
                                    : foliageType.proceduralExclusionMask;
                                if (maskData.empty())
                                {
                                    return;
                                }

                                Asset::AssetHandleBase& maskTexture = uploadInclusionMask
                                    ? gpuTypeState.inclusionMaskTexture
                                    : gpuTypeState.exclusionMaskTexture;
                                u64& maskTextureRevision = uploadInclusionMask
                                    ? gpuTypeState.inclusionMaskTextureRevision
                                    : gpuTypeState.exclusionMaskTextureRevision;
                                const u64 targetRevision = uploadInclusionMask
                                    ? terrain->foliage.grassInclusionMaskRevision
                                    : terrain->foliage.grassExclusionMaskRevision;
                                bool& maskDirty = uploadInclusionMask
                                    ? foliageType.proceduralInclusionMaskDirty
                                    : foliageType.proceduralExclusionMaskDirty;
                                if (maskTexture.IsValid()
                                    && maskTextureRevision == targetRevision
                                    && !maskDirty)
                                {
                                    return;
                                }

                                const u32 res = std::max(foliageType.proceduralDensityMapResolution, 1u);
                                const usize texelCount = static_cast<usize>(res) * static_cast<usize>(res);
                                if (maskData.size() < texelCount)
                                {
                                    return;
                                }

                                std::vector<u8> pixels(texelCount * 4u, 0u);
                                for (usize texelIndex = 0u; texelIndex < texelCount; ++texelIndex)
                                {
                                    const u8 encoded = static_cast<u8>(
                                        std::clamp(maskData[texelIndex] * 255.0f, 0.0f, 255.0f));
                                    pixels[texelIndex * 4u + 0u] = encoded;
                                    pixels[texelIndex * 4u + 1u] = encoded;
                                    pixels[texelIndex * 4u + 2u] = encoded;
                                    pixels[texelIndex * 4u + 3u] = 255u;
                                }

                                bool uploaded = false;
                                if (!maskTexture.IsValid())
                                {
                                    u32 textureIndex = 0u;
                                    uploaded = renderer.RegisterRuntimeTextureRgba8(
                                        Span<const u8>(pixels.data(), pixels.size()),
                                        res,
                                        res,
                                        textureIndex,
                                        false);
                                    if (uploaded)
                                    {
                                        maskTexture = Asset::AssetHandleBase{ textureIndex, 1u };
                                    }
                                }
                                else
                                {
                                    uploaded = renderer.UpdateRuntimeTextureRgba8(
                                        maskTexture.index,
                                        Span<const u8>(pixels.data(), pixels.size()),
                                        res,
                                        res);
                                }

                                if (uploaded)
                                {
                                    maskTextureRevision = targetRevision;
                                    maskDirty = false;
                                }
                            };

                            uploadHeightTextureIfNeeded();
                            const bool terrainWeightTextureReady = UploadTerrainWeightmapsIfDirty(renderer, *terrain);

                            for (u32 procTypeIdx = 0; procTypeIdx < static_cast<u32>(terrain->foliage.foliageTypes.size()); ++procTypeIdx)
                            {
                                Scene::FoliageType& foliageType = terrain->foliage.foliageTypes[procTypeIdx];
                                Scene::FoliageType normalizedType = foliageType;
                                Scene::ApplyFoliageTypeDefaults(normalizedType);
                                if (!Scene::IsProceduralGrassRenderType(normalizedType.renderType) || !normalizedType.enabled)
                                {
                                    continue;
                                }

                                auto gpuTypeIt = terrain->foliage.proceduralGpuTypes.find(procTypeIdx);
                                if (gpuTypeIt == terrain->foliage.proceduralGpuTypes.end())
                                {
                                    continue;
                                }

                                Scene::ProceduralGrassGpuTypeState& gpuTypeState = gpuTypeIt->second;
                                if (gpuTypeState.dispatchChunks.empty())
                                {
                                    continue;
                                }

                                uploadMaskTextureIfNeeded(foliageType, true, gpuTypeState);
                                uploadMaskTextureIfNeeded(foliageType, false, gpuTypeState);

                                std::array<u32, Render::BindlessMeshDrawDesc::kMaxGrassTextureParameters> grassTextureIndices = {};
                                for (u32 textureIndex = 0u;
                                     textureIndex < normalizedType.grassTextureParameters.size()
                                        && textureIndex < Render::BindlessMeshDrawDesc::kMaxGrassTextureParameters;
                                     ++textureIndex)
                                {
                                    const Asset::AssetID textureAssetId = normalizedType.grassTextureParameters[textureIndex].texture;
                                    u32 resolvedTextureIndex = Genesis::kInvalidIndex;
                                    if (textureAssetId.IsValid())
                                    {
                                        static_cast<void>(m_materialResolver.TryResolveTextureIndex(
                                            textureAssetId,
                                            renderer,
                                            resolvedTextureIndex));
                                    }
                                    grassTextureIndices[textureIndex] = resolvedTextureIndex;
                                }

                                auto resolveLodMeshAsset = [&](u32 lodIndex) -> Asset::AssetID
                                {
                                    if (lodIndex < static_cast<u32>(normalizedType.lodLevels.size()))
                                    {
                                        const Scene::ProceduralGrassLODLevel& lod = normalizedType.lodLevels[lodIndex];
                                        if (lod.mesh.IsValid())
                                        {
                                            return lod.mesh;
                                        }
                                    }
                                    return normalizedType.mesh;
                                };

                                auto resolveLodMaterialSlots = [&](u32 lodIndex) -> std::vector<Asset::AssetID>
                                {
                                    if (lodIndex < static_cast<u32>(normalizedType.lodLevels.size()))
                                    {
                                        const Scene::ProceduralGrassLODLevel& lod = normalizedType.lodLevels[lodIndex];
                                        if (!lod.materialSlots.empty())
                                        {
                                            return lod.materialSlots;
                                        }
                                        if (lod.material.IsValid())
                                        {
                                            return { lod.material };
                                        }
                                    }
                                    if (!normalizedType.materialSlots.empty())
                                    {
                                        return normalizedType.materialSlots;
                                    }
                                    if (normalizedType.material.IsValid())
                                    {
                                        return { normalizedType.material };
                                    }
                                    return {};
                                };

                                Render::ProceduralGrassTypeGPU typeGpu{};
                                typeGpu.seed = normalizedType.proceduralSeed;
                                typeGpu.candidatesPerAxis = std::clamp(normalizedType.proceduralCandidatesPerAxis, 1u, 64u);
                                typeGpu.densityMapTextureIndex = gpuTypeState.inclusionMaskTexture.IsValid()
                                    ? gpuTypeState.inclusionMaskTexture.index
                                    : Genesis::kInvalidIndex;
                                typeGpu.terrainLayerMaskCount = 0u;
                                typeGpu.cellSize = std::max(normalizedType.proceduralCellSize, 0.1f);
                                typeGpu.density = (normalizedType.proceduralBaseDensity > 0.0f)
                                    ? normalizedType.proceduralBaseDensity
                                    : 0.5f;
                                typeGpu.cullDistance = std::max(normalizedType.proceduralCullDistance, 0.0f);
                                typeGpu.jitterStrength = std::clamp(normalizedType.proceduralJitterStrength, 0.0f, 1.0f);
                                typeGpu.patchScale = std::max(normalizedType.proceduralPatchScale, 0.0001f);
                                typeGpu.patchThreshold = std::clamp(normalizedType.proceduralPatchThreshold, 0.0f, 1.0f);
                                typeGpu.minScale = normalizedType.minScale;
                                typeGpu.maxScale = normalizedType.maxScale;
                                typeGpu.minHeight = normalizedType.minHeight;
                                typeGpu.maxHeight = normalizedType.maxHeight;
                                typeGpu.minSlope = normalizedType.minSlope;
                                typeGpu.maxSlope = normalizedType.maxSlope;
                                typeGpu.surfaceOffset = std::clamp(normalizedType.proceduralSurfaceOffset, 0.0f, 0.05f);
                                typeGpu.layerBlendMode = static_cast<u32>(normalizedType.proceduralLayerBlendMode);
                                typeGpu.spawnMode = static_cast<u32>(normalizedType.proceduralSpawnMode);
                                typeGpu.inclusionMaskTextureIndex = gpuTypeState.inclusionMaskTexture.IsValid()
                                    ? gpuTypeState.inclusionMaskTexture.index
                                    : Genesis::kInvalidIndex;
                                typeGpu.exclusionMaskTextureIndex = gpuTypeState.exclusionMaskTexture.IsValid()
                                    ? gpuTypeState.exclusionMaskTexture.index
                                    : Genesis::kInvalidIndex;
                                typeGpu.alignToSurface = normalizedType.alignToSurface ? 1u : 0u;
                                typeGpu.randomYaw = normalizedType.randomYaw ? 1u : 0u;
                                typeGpu.cellRandomOffsetStrength = normalizedType.cellRandomOffsetStrength;
                                typeGpu.cellRotationRangeDegrees = 0.0f;
                                typeGpu.densityVariationScale = normalizedType.densityVariationScale;
                                typeGpu.densityVariationStrength = normalizedType.densityVariationStrength;
                                const bool hasTerrainWeightTexture =
                                    terrainWeightTextureReady
                                    && !terrain->effectiveWeightmaps.empty()
                                    && terrain->effectiveWeightmaps[0].gpuTexture.IsValid();
                                for (const Scene::GrassLayerMask& mask : normalizedType.proceduralAllowedTerrainLayers)
                                {
                                    if (typeGpu.terrainLayerMaskCount >= 4u || !hasTerrainWeightTexture)
                                    {
                                        break;
                                    }
                                    if (mask.layerIndex < 0 || mask.layerIndex >= Scene::TerrainComponent::MaxPaintLayers)
                                    {
                                        continue;
                                    }

                                    const u32 writeIndex = typeGpu.terrainLayerMaskCount;
                                    typeGpu.terrainLayerIndices[writeIndex] = mask.layerIndex;
                                    typeGpu.terrainLayerMinWeights[writeIndex] = mask.minWeight;
                                    typeGpu.terrainLayerInfluences[writeIndex] = mask.influence;
                                    typeGpu.terrainLayerModes[writeIndex] = static_cast<u32>(mask.mode);
                                    ++typeGpu.terrainLayerMaskCount;
                                }

                                const Mat4x4 inverseTerrainWorld = transform.worldMatrix.Inverse();
                                const Vec3 localGrassCameraPosition = inverseTerrainWorld.TransformPoint(activeRenderCameraPosition);
                                const u32 lodCount = static_cast<u32>(normalizedType.lodLevels.size());
                                std::vector<std::vector<Render::ProceduralGrassChunkDispatchGPU>> dispatchChunksByLod(
                                    std::max(lodCount, 1u));
                                std::vector<u32> candidateCountByLod(std::max(lodCount, 1u), 0u);
                                auto appendDispatchChunkForLod = [&](
                                    const Scene::ProceduralGrassChunkDispatchGPU& chunk,
                                    u32 lodIndex)
                                {
                                    if (lodIndex >= dispatchChunksByLod.size())
                                    {
                                        return;
                                    }
                                    if (lodIndex >= normalizedType.lodLevels.size()
                                        || !normalizedType.lodLevels[lodIndex].enabled)
                                    {
                                        return;
                                    }

                                    const Scene::ProceduralGrassLODLevel& lod = normalizedType.lodLevels[lodIndex];
                                    Render::ProceduralGrassChunkDispatchGPU out{};
                                    out.chunkX = chunk.chunkX;
                                    out.chunkZ = chunk.chunkZ;
                                    out.grassTypeIndex = chunk.grassTypeIndex;
                                    out.lodIndex = lodIndex;
                                    out.cellsPerChunk = chunk.cellsPerChunk;
                                    out.candidatesPerAxis = chunk.candidatesPerAxis;
                                    out.densityMultiplier = std::clamp(lod.densityMultiplier, 0.0f, 1.0f);
                                    out.jitterMultiplier = chunk.jitterMultiplier;
                                    out.minScale = std::max(lod.minScale, 0.0f);
                                    out.maxScale = std::max(lod.maxScale, out.minScale);
                                    out.maxInstancesForChunk = std::max(chunk.maxInstancesForChunk, 1u);
                                    out.chunkInstanceBaseOffset = 0u;
                                    dispatchChunksByLod[lodIndex].push_back(out);

                                    const u32 cellsPerChunk = std::max(chunk.cellsPerChunk, 1u);
                                    const u32 candidatesPerAxis = std::max(chunk.candidatesPerAxis, 1u);
                                    candidateCountByLod[lodIndex] += cellsPerChunk * cellsPerChunk * candidatesPerAxis * candidatesPerAxis;
                                };
                                auto resolveLodDistanceRange = [&](u32 lodIndex, f32& outStart, f32& outEnd)
                                {
                                    outStart = 0.0f;
                                    outEnd = std::numeric_limits<f32>::max();
                                    if (!normalizedType.enableChunkLOD || lodIndex >= normalizedType.lodLevels.size())
                                    {
                                        return;
                                    }

                                    const f32 lodStart = std::max(normalizedType.lodLevels[lodIndex].startDistance, 0.0f);
                                    f32 minEnabledStart = std::numeric_limits<f32>::max();
                                    f32 nextEnabledStart = std::numeric_limits<f32>::max();
                                    for (const Scene::ProceduralGrassLODLevel& lod : normalizedType.lodLevels)
                                    {
                                        if (!lod.enabled)
                                        {
                                            continue;
                                        }

                                        const f32 startDistance = std::max(lod.startDistance, 0.0f);
                                        minEnabledStart = std::min(minEnabledStart, startDistance);
                                        if (startDistance > lodStart)
                                        {
                                            nextEnabledStart = std::min(nextEnabledStart, startDistance);
                                        }
                                    }

                                    outStart = (lodStart <= minEnabledStart) ? 0.0f : lodStart;
                                    outEnd = nextEnabledStart;
                                };

                                for (const Scene::ProceduralGrassChunkDispatchGPU& chunk : gpuTypeState.dispatchChunks)
                                {
                                    if (normalizedType.enableChunkLOD)
                                    {
                                        for (u32 lodIndex = 0u; lodIndex < lodCount; ++lodIndex)
                                        {
                                            appendDispatchChunkForLod(chunk, lodIndex);
                                        }
                                    }
                                    else
                                    {
                                        appendDispatchChunkForLod(chunk, 0u);
                                    }
                                }

                                const u32 grassShaderAssetHigh = static_cast<u32>(normalizedType.grassShader.high & 0xFFFFFFFFull);
                                const u32 grassShaderAssetLow = static_cast<u32>(normalizedType.grassShader.low & 0xFFFFFFFFull);
                                u32 uploadedWindEnabled = 0u;
                                f32 uploadedWindAmplitude = 0.0f;
                                f32 uploadedWindFrequency = 0.0f;
                                f32 uploadedWindStiffness = 0.0f;
                                f32 uploadedWindGustStrength = 0.0f;

                                struct ProceduralSubMeshPrep
                                {
                                    u32 indexOffset = 0u;
                                    u32 indexCount = 0u;
                                    u32 importedSlotIndex = Render::BindlessMeshDrawDesc::kMaxGrassFloatParameters;
                                    Asset::AssetID slotMaterialAssetId = Asset::AssetID::Invalid();
                                    bool materialResolved = false;
                                    u32 albedoTextureIndex = Genesis::kInvalidIndex;
                                    u32 emissiveTextureIndex = Genesis::kInvalidIndex;
                                    Scene::MaterialComponent resolvedMaterial{};
                                };

                                for (u32 lodIndex = 0u; lodIndex < static_cast<u32>(dispatchChunksByLod.size()); ++lodIndex)
                                {
                                    std::vector<Render::ProceduralGrassChunkDispatchGPU>& lodDispatchChunks = dispatchChunksByLod[lodIndex];
                                    if (lodDispatchChunks.empty())
                                    {
                                        continue;
                                    }

                                    u32 lodInstanceCapacity = 0u;
                                    for (Render::ProceduralGrassChunkDispatchGPU& dispatchChunk : lodDispatchChunks)
                                    {
                                        dispatchChunk.chunkInstanceBaseOffset = lodInstanceCapacity;
                                        lodInstanceCapacity += std::max(dispatchChunk.maxInstancesForChunk, 1u);
                                    }
                                    lodInstanceCapacity = std::max(lodInstanceCapacity, 1u);

                                    const Asset::AssetID lodMeshAsset = resolveLodMeshAsset(lodIndex);
                                    const auto runtimeHandle = m_assetManager->GetAsset<Asset::GenaRuntimeAssetTag>(lodMeshAsset);
                                    const Asset::AssetHandleBase procMeshHandle = runtimeHandle.ToBase();
                                    if (!procMeshHandle.IsValid())
                                    {
                                        continue;
                                    }

                                    const u64 procMeshKey = BuildMeshKey(procMeshHandle);
                                    Asset::GenaMeshView procMeshView{};
                                    bool procMeshValid = false;
                                    const auto cachedProcMeshView = s_meshViewCache.find(procMeshKey);
                                    if (cachedProcMeshView != s_meshViewCache.end())
                                    {
                                        procMeshView = cachedProcMeshView->second.mesh;
                                        procMeshValid = cachedProcMeshView->second.valid;
                                    }

                                    if (!procMeshValid)
                                    {
                                        const auto stateResult = m_ctx->assetRegistry->GetState(procMeshHandle);
                                        if (stateResult.IsOk() && stateResult.Value() == Asset::AssetLoadState::Loaded)
                                        {
                                            const auto dataResult = m_ctx->assetRegistry->GetBinaryData(procMeshHandle);
                                            if (dataResult.IsOk())
                                            {
                                                const Span<const u8> data = dataResult.Value();
                                                if (data.Data() != nullptr && data.Size() > 0)
                                                {
                                                    CachedMeshView cached{};
                                                    cached.ownedBytes.assign(data.Data(), data.Data() + data.Size());
                                                    if (TryParseMeshViewFromOwnedBytes(cached.ownedBytes, cached.mesh, cached.valid))
                                                    {
                                                        procMeshView = cached.mesh;
                                                        procMeshValid = true;
                                                    }
                                                    s_meshViewCache.insert_or_assign(procMeshKey, std::move(cached));
                                                }
                                            }
                                        }
                                    }

                                    if (!procMeshValid || procMeshView.indexCount == 0u)
                                    {
                                        continue;
                                    }

                                    Scene::MeshComponent foliageMesh{};
                                    foliageMesh.meshAssetId = lodMeshAsset;
                                    foliageMesh.materialSlots = resolveLodMaterialSlots(lodIndex);
                                    foliageMesh.materialAssetId = !foliageMesh.materialSlots.empty()
                                        ? foliageMesh.materialSlots[0]
                                        : normalizedType.material;

                                    const u32 subMeshCount = procMeshView.subMeshCount > 0u ? procMeshView.subMeshCount : 1u;
                                    std::vector<ProceduralSubMeshPrep> subMeshPreps(subMeshCount);
                                    for (u32 subMeshIndex = 0u; subMeshIndex < subMeshCount; ++subMeshIndex)
                                    {
                                        ProceduralSubMeshPrep& prep = subMeshPreps[subMeshIndex];
                                        if (procMeshView.subMeshCount > 0u)
                                        {
                                            const Asset::GenaMeshSubMesh subMesh = procMeshView.GetSubMesh(subMeshIndex);
                                            prep.indexOffset = subMesh.indexOffset;
                                            prep.indexCount = subMesh.indexCount;
                                            prep.importedSlotIndex = subMesh.materialIndex;
                                        }
                                        else
                                        {
                                            prep.indexOffset = 0u;
                                            prep.indexCount = procMeshView.indexCount;
                                        }

                                        prep.slotMaterialAssetId = ResolveFoliageSubMeshMaterialSlot(
                                            foliageMesh.materialSlots,
                                            prep.importedSlotIndex,
                                            Render::BindlessMeshDrawDesc::kMaxGrassFloatParameters,
                                            subMeshIndex,
                                            subMeshCount);

                                        if (!viewportWireframeDebug)
                                        {
                                            const Runtime::MaterialResolveRequest materialRequest{
                                                foliageMesh.meshAssetId,
                                                foliageMesh.materialAssetId,
                                                prep.slotMaterialAssetId,
                                                prep.importedSlotIndex,
                                                nullptr,
                                                nullptr };
                                            if (m_materialResolver.TryResolveEffectiveMaterial(materialRequest, prep.resolvedMaterial))
                                            {
                                                prep.albedoTextureIndex = ResolveMaterialTextureIndex(prep.resolvedMaterial, renderer);
                                                prep.emissiveTextureIndex = ResolveEmissiveTextureIndex(prep.resolvedMaterial, renderer);
                                                prep.materialResolved = true;
                                            }
                                        }
                                    }

                                    for (u32 subMeshIndex = 0u; subMeshIndex < subMeshCount; ++subMeshIndex)
                                    {
                                        const ProceduralSubMeshPrep& prep = subMeshPreps[subMeshIndex];

                                        Render::GrassRenderBatchDesc drawBatch{};
                                        drawBatch.batchKey = HashCombine(
                                            terrainTransformHash,
                                            HashCombine(
                                                HashCombine(static_cast<u64>(procTypeIdx + 1u), static_cast<u64>(lodIndex + 1u)),
                                                static_cast<u64>(subMeshIndex + 1u)));
                                        drawBatch.meshKey = procMeshKey;
                                        drawBatch.vertexData = procMeshView.vertexData;
                                        drawBatch.indexData = procMeshView.indexData;
                                        drawBatch.vertexStride = procMeshView.vertexStride;
                                        drawBatch.indexElementSize = procMeshView.indexElementSize;
                                        drawBatch.indexCount = prep.indexCount;
                                        drawBatch.firstIndex = prep.indexOffset;
                                        drawBatch.vertexOffset = 0;
                                        drawBatch.castShadows = normalizedType.castShadows;
                                        if (viewportWireframeDebug)
                                        {
                                            drawBatch.materialType = Render::BindlessMeshDrawDesc::MaterialType::Unlit;
                                            drawBatch.baseColor = Vec4(0.08f, 0.92f, 0.72f, 1.0f);
                                            drawBatch.roughness = 1.0f;
                                            drawBatch.metallic = 0.0f;
                                            drawBatch.twoSided = prep.resolvedMaterial.twoSided;
                                            drawBatch.alphaType = Render::BindlessMeshDrawDesc::AlphaType::Opaque;
                                        }
                                        else
                                        {
                                            drawBatch.baseColor = Vec4::One();
                                            drawBatch.materialType = Render::BindlessMeshDrawDesc::MaterialType::Lit;
                                            drawBatch.roughness = 0.5f;
                                            drawBatch.specular = 0.5f;
                                            drawBatch.metallic = 0.0f;
                                            drawBatch.alphaType = Render::BindlessMeshDrawDesc::AlphaType::Opaque;
                                            drawBatch.alphaCutoff = 0.5f;
                                            drawBatch.uvType = Render::BindlessMeshDrawDesc::UVType::Repeat;
                                            drawBatch.uvTiling = Vec2::One();
                                            drawBatch.uvOffset = Vec2::Zero();
                                            drawBatch.uvScrollSpeed = Vec2::Zero();
                                            drawBatch.uvRotationSpeed = 0.0f;
                                            drawBatch.emissiveColor = Vec3::Zero();
                                            drawBatch.emissiveIntensity = 1.0f;
                                            drawBatch.emissiveTextureIndex = Genesis::kInvalidIndex;
                                            if (prep.materialResolved)
                                            {
                                                Runtime::MaterialResolver::ApplyMaterialToDraw(
                                                    prep.resolvedMaterial,
                                                    prep.albedoTextureIndex,
                                                    prep.emissiveTextureIndex,
                                                    drawBatch);
                                            }
                                        }

                                        drawBatch.grassShaderAssetHigh = grassShaderAssetHigh;
                                        drawBatch.grassShaderAssetLow = grassShaderAssetLow;
                                        drawBatch.grassFloatCount = std::min(
                                            static_cast<u32>(normalizedType.grassFloatParameters.size()),
                                            Render::BindlessMeshDrawDesc::kMaxGrassFloatParameters);
                                        for (u32 floatIndex = 0u; floatIndex < drawBatch.grassFloatCount; ++floatIndex)
                                        {
                                            drawBatch.grassFloatValues[floatIndex] = normalizedType.grassFloatParameters[floatIndex].value;
                                        }
                                        drawBatch.grassVectorCount = std::min(
                                            static_cast<u32>(normalizedType.grassVectorParameters.size()),
                                            Render::BindlessMeshDrawDesc::kMaxGrassVectorParameters);
                                        for (u32 vectorIndex = 0u; vectorIndex < drawBatch.grassVectorCount; ++vectorIndex)
                                        {
                                            const glm::vec4 value = normalizedType.grassVectorParameters[vectorIndex].value;
                                            drawBatch.grassVectorValues[vectorIndex] = Vec4(value.x, value.y, value.z, value.w);
                                        }
                                        drawBatch.grassTextureCount = std::min(
                                            static_cast<u32>(normalizedType.grassTextureParameters.size()),
                                            Render::BindlessMeshDrawDesc::kMaxGrassTextureParameters);
                                        std::memcpy(
                                            drawBatch.grassTextureIndices,
                                            grassTextureIndices.data(),
                                            sizeof(u32) * static_cast<usize>(drawBatch.grassTextureCount));
                                        drawBatch.debugDisableWind = true;
                                        drawBatch.debugForceSimpleWind = m_foliageEditorState.debugForceSimpleGrassWind;

                                        Render::ProceduralGrassGpuBatchDesc gpuBatch{};
                                        gpuBatch.draw = drawBatch;
                                        gpuBatch.dispatchChunks = Span<const Render::ProceduralGrassChunkDispatchGPU>(
                                            lodDispatchChunks.data(),
                                            lodDispatchChunks.size());
                                        gpuBatch.type = typeGpu;
                                        gpuBatch.terrainWorld = transform.worldMatrix;
                                        gpuBatch.terrainWidth = terrain->width;
                                        gpuBatch.terrainLength = terrain->length;
                                        gpuBatch.terrainMaxHeight = terrain->maxHeight;
                                        gpuBatch.cameraLocalX = localGrassCameraPosition.x;
                                        gpuBatch.cameraLocalZ = localGrassCameraPosition.z;
                                        gpuBatch.fadeDistance = std::max(normalizedType.proceduralFadeDistance, 0.0f);
                                        resolveLodDistanceRange(lodIndex, gpuBatch.lodStartDistance, gpuBatch.lodEndDistance);
                                        gpuBatch.terrainHeightTextureIndex = terrain->heightmapGpuTexture.IsValid()
                                            ? terrain->heightmapGpuTexture.index
                                            : Genesis::kInvalidIndex;
                                        gpuBatch.terrainWeightTextureIndex =
                                            hasTerrainWeightTexture ? terrain->effectiveWeightmaps[0].gpuTexture.index : Genesis::kInvalidIndex;
                                        gpuBatch.maxGeneratedInstances = lodInstanceCapacity;
                                        gpuBatch.generationRevision = HashCombine(
                                            HashCombine(terrain->foliage.terrainHeightRevision, terrain->foliage.terrainPaintRevision),
                                            HashCombine(
                                                gpuTypeState.dispatchRevision,
                                                HashCombine(
                                                    HashCombine(
                                                        terrain->foliage.grassInclusionMaskRevision,
                                                        terrain->foliage.grassExclusionMaskRevision),
                                                    static_cast<u64>(lodIndex + 1u))));

                                        renderer.SubmitProceduralGrassGpuBatch(gpuBatch);
                                        uploadedWindEnabled = drawBatch.windEnabled ? 1u : 0u;
                                        uploadedWindAmplitude = drawBatch.windAmplitude;
                                        uploadedWindFrequency = drawBatch.windFrequency;
                                        uploadedWindStiffness = drawBatch.windStiffness;
                                        uploadedWindGustStrength = drawBatch.windGustStrength;
                                        ++proceduralDrawCalls;
                                        ++proceduralInstancedDrawCalls;
                                    }

                                    ++proceduralRenderGroups;
                                    proceduralSubmittedInstances += candidateCountByLod[lodIndex];
                                    terrain->foliage.proceduralGrassStats.candidateCount += candidateCountByLod[lodIndex];
                                }

                                terrain->foliage.stats.proceduralGrassJitterStrengthUploaded = normalizedType.proceduralJitterStrength;
                                terrain->foliage.stats.proceduralGrassCellRandomOffsetStrengthUploaded = normalizedType.cellRandomOffsetStrength;
                                terrain->foliage.stats.proceduralGrassCellRotationRangeUploaded = normalizedType.cellRotationRangeDegrees;
                                terrain->foliage.stats.proceduralGrassWindEnabledUploaded = uploadedWindEnabled;
                                terrain->foliage.stats.proceduralGrassWindAmplitudeUploaded = uploadedWindAmplitude;
                                terrain->foliage.stats.proceduralGrassWindFrequencyUploaded = uploadedWindFrequency;
                                terrain->foliage.stats.proceduralGrassWindStiffnessUploaded = uploadedWindStiffness;
                                terrain->foliage.stats.proceduralGrassWindGustStrengthUploaded = uploadedWindGustStrength;
                            }

                            const Render::ProceduralGrassGpuDebugStats gpuDebugStats =
                                renderer.GetLastFrameProceduralGrassGpuDebugStats();
                            terrain->foliage.stats.proceduralGeneratedInstances = gpuDebugStats.generatedInstanceCount;
                            terrain->foliage.stats.proceduralGrassCandidateCount = gpuDebugStats.candidateCount;
                            terrain->foliage.stats.proceduralGrassAcceptedCount = gpuDebugStats.acceptedInstanceCount;
                            terrain->foliage.stats.proceduralGrassGpuInstanceCapacity =
                                terrain->foliage.stats.proceduralGrassTotalGpuReservedInstanceBudget;
                            terrain->foliage.stats.proceduralGrassMaxCandidateCapacity =
                                std::max(terrain->foliage.maxGrassCandidatesPerFrame, 1u);
                            terrain->foliage.stats.proceduralGrassDroppedInstances = gpuDebugStats.droppedInstanceCount;
                            terrain->foliage.stats.proceduralGrassDroppedInstancesPerChunk = gpuDebugStats.droppedInstancesPerChunk;
                            terrain->foliage.stats.proceduralGrassIndirectInstanceCount = gpuDebugStats.indirectInstanceCount;
                            terrain->foliage.stats.proceduralGrassActiveIndirectDrawCount = gpuDebugStats.activeIndirectDrawCount;
                            terrain->foliage.stats.proceduralGrassBufferOverflowFlag = gpuDebugStats.bufferOverflowFlag;
                            terrain->foliage.stats.proceduralGrassCounterOverflowFlag = std::max(
                                terrain->foliage.stats.proceduralGrassCounterOverflowFlag,
                                gpuDebugStats.counterOverflowFlag);
                            terrain->foliage.stats.proceduralGrassComputeDispatchCount = gpuDebugStats.computeDispatchCount;
                            terrain->foliage.stats.proceduralGrassJitterStrengthGpu = gpuDebugStats.jitterStrengthGpu;
                            terrain->foliage.stats.proceduralGrassCellRandomOffsetStrengthUploaded = gpuDebugStats.cellRandomOffsetStrengthGpu;
                            terrain->foliage.stats.proceduralGrassCellRotationRangeUploaded = gpuDebugStats.cellRotationRangeGpu;
                            terrain->foliage.stats.proceduralGrassRejectOutOfBounds = gpuDebugStats.rejectOutOfBoundsCount;
                            terrain->foliage.stats.proceduralGrassRejectInclusion = gpuDebugStats.rejectInclusionCount;
                            terrain->foliage.stats.proceduralGrassRejectExclusion = gpuDebugStats.rejectExclusionCount;
                            terrain->foliage.stats.proceduralGrassRejectLayer = gpuDebugStats.rejectLayerCount;
                            terrain->foliage.stats.proceduralGrassRejectPatch = gpuDebugStats.rejectPatchCount;
                            terrain->foliage.stats.proceduralGrassRejectHeight = gpuDebugStats.rejectHeightCount;
                            terrain->foliage.stats.proceduralGrassRejectSlope = gpuDebugStats.rejectSlopeCount;
                            terrain->foliage.stats.proceduralGrassRejectDensity = gpuDebugStats.rejectDensityCount;
                        }
                        else
                        {
                            for (u32 procTypeIdx = 0; procTypeIdx < static_cast<u32>(terrain->foliage.foliageTypes.size()); ++procTypeIdx)
                            {
                                const auto& foliageType = terrain->foliage.foliageTypes[procTypeIdx];
                                if (!Scene::IsProceduralGrassRenderType(foliageType.renderType))
                                {
                                    continue;
                                }
                                if (!foliageType.enabled)
                                {
                                    continue;
                                }

                                auto groupCacheIt = terrain->foliage.proceduralRenderGroupCaches.find(procTypeIdx);
                                if (groupCacheIt == terrain->foliage.proceduralRenderGroupCaches.end())
                                {
                                    continue;
                                }
                                const Scene::ProceduralGrassRenderGroupCache& renderGroupCache = groupCacheIt->second;
                                if (renderGroupCache.orderedKeys.empty())
                                {
                                    continue;
                                }
                                proceduralRenderGroups += static_cast<u32>(renderGroupCache.orderedKeys.size());

                                std::array<u32, Render::BindlessMeshDrawDesc::kMaxGrassTextureParameters> grassTextureIndices = {};
                                for (u32 textureIndex = 0u;
                                     textureIndex < foliageType.grassTextureParameters.size()
                                        && textureIndex < Render::BindlessMeshDrawDesc::kMaxGrassTextureParameters;
                                     ++textureIndex)
                                {
                                    const Asset::AssetID textureAssetId = foliageType.grassTextureParameters[textureIndex].texture;
                                    u32 resolvedTextureIndex = Genesis::kInvalidIndex;
                                    if (textureAssetId.IsValid())
                                    {
                                        static_cast<void>(m_materialResolver.TryResolveTextureIndex(
                                            textureAssetId,
                                            renderer,
                                            resolvedTextureIndex));
                                    }
                                    grassTextureIndices[textureIndex] = resolvedTextureIndex;
                                }

                                const u32 grassShaderAssetHigh = static_cast<u32>(foliageType.grassShader.high & 0xFFFFFFFFull);
                                const u32 grassShaderAssetLow = static_cast<u32>(foliageType.grassShader.low & 0xFFFFFFFFull);

                                for (const Scene::ProceduralGrassRenderGroupKey& groupStateKey : renderGroupCache.orderedKeys)
                                {
                                    const auto groupIt = renderGroupCache.groups.find(groupStateKey);
                                    if (groupIt == renderGroupCache.groups.end())
                                    {
                                        continue;
                                    }
                                    auto& group = const_cast<Scene::ProceduralGrassRenderGroup&>(groupIt->second);
                                    if (group.instanceCount == 0u || group.instanceTransforms.empty())
                                    {
                                        continue;
                                    }

                                    const auto runtimeHandle = m_assetManager->GetAsset<Asset::GenaRuntimeAssetTag>(group.mesh);
                                    const Asset::AssetHandleBase procMeshHandle = runtimeHandle.ToBase();
                                    if (!procMeshHandle.IsValid())
                                    {
                                        continue;
                                    }

                                    const u64 procMeshKey = BuildMeshKey(procMeshHandle);
                                    Asset::GenaMeshView procMeshView{};
                                    bool procMeshValid = false;
                                    const auto cachedProcMeshView = s_meshViewCache.find(procMeshKey);
                                    if (cachedProcMeshView != s_meshViewCache.end())
                                    {
                                        procMeshView = cachedProcMeshView->second.mesh;
                                        procMeshValid = cachedProcMeshView->second.valid;
                                    }

                                    if (!procMeshValid)
                                    {
                                        const auto stateResult = m_ctx->assetRegistry->GetState(procMeshHandle);
                                        if (stateResult.IsOk() && stateResult.Value() == Asset::AssetLoadState::Loaded)
                                        {
                                            const auto dataResult = m_ctx->assetRegistry->GetBinaryData(procMeshHandle);
                                            if (dataResult.IsOk())
                                            {
                                                const Span<const u8> data = dataResult.Value();
                                                if (data.Data() != nullptr && data.Size() > 0)
                                                {
                                                    CachedMeshView cached{};
                                                    cached.ownedBytes.assign(data.Data(), data.Data() + data.Size());
                                                    if (TryParseMeshViewFromOwnedBytes(cached.ownedBytes, cached.mesh, cached.valid))
                                                    {
                                                        procMeshView = cached.mesh;
                                                        procMeshValid = true;
                                                    }
                                                    s_meshViewCache.insert_or_assign(procMeshKey, std::move(cached));
                                                }
                                            }
                                        }
                                    }

                                    if (!procMeshValid || procMeshView.indexCount == 0u)
                                    {
                                        continue;
                                    }

                                    Scene::MeshComponent foliageMesh{};
                                    foliageMesh.meshAssetId = group.mesh;
                                    foliageMesh.materialAssetId = group.material;
                                    foliageMesh.materialSlots = group.materialSlots;
                                    if (foliageMesh.materialSlots.empty() && group.material.IsValid())
                                    {
                                        foliageMesh.materialSlots.push_back(group.material);
                                    }

                                    struct ProceduralSubMeshPrep
                                    {
                                        u32 indexOffset = 0u;
                                        u32 indexCount = 0u;
                                        u32 importedSlotIndex = Render::BindlessMeshDrawDesc::kMaxGrassFloatParameters;
                                        Asset::AssetID slotMaterialAssetId = Asset::AssetID::Invalid();
                                        bool materialResolved = false;
                                        u32 albedoTextureIndex = Genesis::kInvalidIndex;
                                        u32 emissiveTextureIndex = Genesis::kInvalidIndex;
                                        Scene::MaterialComponent resolvedMaterial{};
                                    };

                                    const u32 subMeshCount = procMeshView.subMeshCount > 0u ? procMeshView.subMeshCount : 1u;
                                    std::vector<ProceduralSubMeshPrep> subMeshPreps(subMeshCount);
                                    for (u32 subMeshIndex = 0u; subMeshIndex < subMeshCount; ++subMeshIndex)
                                    {
                                        ProceduralSubMeshPrep& prep = subMeshPreps[subMeshIndex];
                                        if (procMeshView.subMeshCount > 0u)
                                        {
                                            const Asset::GenaMeshSubMesh subMesh = procMeshView.GetSubMesh(subMeshIndex);
                                            prep.indexOffset = subMesh.indexOffset;
                                            prep.indexCount = subMesh.indexCount;
                                            prep.importedSlotIndex = subMesh.materialIndex;
                                        }
                                        else
                                        {
                                            prep.indexOffset = 0u;
                                            prep.indexCount = procMeshView.indexCount;
                                        }

                                        prep.slotMaterialAssetId = ResolveFoliageSubMeshMaterialSlot(
                                            foliageMesh.materialSlots,
                                            prep.importedSlotIndex,
                                            Render::BindlessMeshDrawDesc::kMaxGrassFloatParameters,
                                            subMeshIndex,
                                            subMeshCount);

                                        if (!viewportWireframeDebug)
                                        {
                                            const Runtime::MaterialResolveRequest materialRequest{
                                                foliageMesh.meshAssetId,
                                                foliageMesh.materialAssetId,
                                                prep.slotMaterialAssetId,
                                                prep.importedSlotIndex,
                                                nullptr,
                                                nullptr };
                                            if (m_materialResolver.TryResolveEffectiveMaterial(materialRequest, prep.resolvedMaterial))
                                            {
                                                prep.albedoTextureIndex = ResolveMaterialTextureIndex(prep.resolvedMaterial, renderer);
                                                prep.emissiveTextureIndex = ResolveEmissiveTextureIndex(prep.resolvedMaterial, renderer);
                                                prep.materialResolved = true;
                                            }
                                        }
                                    }

                                    std::vector<Mat4x4> worldInstances{};
                                    worldInstances.reserve(group.instanceTransforms.size());
                                    for (const Mat4x4& localTransform : group.instanceTransforms)
                                    {
                                        worldInstances.push_back(transform.worldMatrix * localTransform);
                                    }
                                    const u64 worldUploadRevision = HashCombine(group.uploadRevision, terrainTransformHash);

                                    for (u32 subMeshIndex = 0u; subMeshIndex < subMeshCount; ++subMeshIndex)
                                    {
                                        const ProceduralSubMeshPrep& prep = subMeshPreps[subMeshIndex];

                                        Render::GrassRenderBatchDesc batch{};
                                        batch.batchKey = HashCombine(
                                            terrainTransformHash,
                                            HashCombine(group.groupKey, static_cast<u64>(subMeshIndex + 1u)));
                                        batch.uploadRevision = worldUploadRevision;
                                        batch.meshKey = procMeshKey;
                                        batch.vertexData = procMeshView.vertexData;
                                        batch.indexData = procMeshView.indexData;
                                        batch.vertexStride = procMeshView.vertexStride;
                                        batch.indexElementSize = procMeshView.indexElementSize;
                                        batch.indexCount = prep.indexCount;
                                        batch.firstIndex = prep.indexOffset;
                                        batch.vertexOffset = 0;
                                        batch.castShadows = group.castShadows;

                                        if (viewportWireframeDebug)
                                        {
                                            batch.materialType = Render::BindlessMeshDrawDesc::MaterialType::Unlit;
                                            batch.baseColor = Vec4(0.08f, 0.92f, 0.72f, 1.0f);
                                            batch.roughness = 1.0f;
                                            batch.metallic = 0.0f;
                                            batch.twoSided = prep.resolvedMaterial.twoSided;
                                            batch.alphaType = Render::BindlessMeshDrawDesc::AlphaType::Opaque;
                                        }
                                        else
                                        {
                                            batch.baseColor = Vec4::One();
                                            batch.materialType = Render::BindlessMeshDrawDesc::MaterialType::Lit;
                                            batch.roughness = 0.5f;
                                            batch.specular = 0.5f;
                                            batch.metallic = 0.0f;
                                            batch.alphaType = Render::BindlessMeshDrawDesc::AlphaType::Opaque;
                                            batch.alphaCutoff = 0.5f;
                                            batch.uvType = Render::BindlessMeshDrawDesc::UVType::Repeat;
                                            batch.uvTiling = Vec2::One();
                                            batch.uvOffset = Vec2::Zero();
                                            batch.uvScrollSpeed = Vec2::Zero();
                                            batch.uvRotationSpeed = 0.0f;
                                            batch.emissiveColor = Vec3::Zero();
                                            batch.emissiveIntensity = 1.0f;
                                            batch.emissiveTextureIndex = Genesis::kInvalidIndex;

                                            if (prep.materialResolved)
                                            {
                                                Runtime::MaterialResolver::ApplyMaterialToDraw(
                                                    prep.resolvedMaterial,
                                                    prep.albedoTextureIndex,
                                                    prep.emissiveTextureIndex,
                                                    batch);
                                            }
                                        }

                                        batch.grassShaderAssetHigh = grassShaderAssetHigh;
                                        batch.grassShaderAssetLow = grassShaderAssetLow;
                                        batch.grassFloatCount = std::min(
                                            static_cast<u32>(foliageType.grassFloatParameters.size()),
                                            Render::BindlessMeshDrawDesc::kMaxGrassFloatParameters);
                                        for (u32 floatIndex = 0u; floatIndex < batch.grassFloatCount; ++floatIndex)
                                        {
                                            batch.grassFloatValues[floatIndex] = foliageType.grassFloatParameters[floatIndex].value;
                                        }
                                        batch.grassVectorCount = std::min(
                                            static_cast<u32>(foliageType.grassVectorParameters.size()),
                                            Render::BindlessMeshDrawDesc::kMaxGrassVectorParameters);
                                        for (u32 vectorIndex = 0u; vectorIndex < batch.grassVectorCount; ++vectorIndex)
                                        {
                                            const glm::vec4 value = foliageType.grassVectorParameters[vectorIndex].value;
                                            batch.grassVectorValues[vectorIndex] = Vec4(value.x, value.y, value.z, value.w);
                                        }
                                        batch.grassTextureCount = std::min(
                                            static_cast<u32>(foliageType.grassTextureParameters.size()),
                                            Render::BindlessMeshDrawDesc::kMaxGrassTextureParameters);
                                        std::memcpy(
                                            batch.grassTextureIndices,
                                            grassTextureIndices.data(),
                                            sizeof(u32) * static_cast<usize>(batch.grassTextureCount));
                                        batch.debugDisableWind = true;
                                        batch.debugForceSimpleWind = m_foliageEditorState.debugForceSimpleGrassWind;
                                        batch.instances = Span<const Mat4x4>(worldInstances.data(), worldInstances.size());

                                        renderer.SubmitGrassBatch(batch);
                                        ++proceduralDrawCalls;
                                        if (group.instanceCount > 1u)
                                        {
                                            ++proceduralInstancedDrawCalls;
                                        }
                                    }

                                    proceduralSubmittedInstances += group.instanceCount;
                                    if (group.lastSubmittedUploadRevision != worldUploadRevision
                                        || group.instanceCapacity < group.instanceCount)
                                    {
                                        ++terrain->foliage.stats.proceduralInstanceBufferUploads;
                                        proceduralUploadBytes += sizeof(Mat4x4) * static_cast<u64>(group.instanceCount);
                                        group.lastSubmittedUploadRevision = worldUploadRevision;
                                        group.instanceCapacity = group.instanceCount;
                                    }
                                }
                            }
                        }

                        terrain->foliage.stats.proceduralRenderGroups = proceduralRenderGroups;
                        terrain->foliage.stats.proceduralDrawCalls = proceduralDrawCalls;
                        terrain->foliage.stats.proceduralInstancedDrawCalls = proceduralInstancedDrawCalls;
                        terrain->foliage.stats.proceduralSubmittedInstances = proceduralSubmittedInstances;
                        terrain->foliage.stats.proceduralUploadBytes = proceduralUploadBytes;
                        terrain->foliage.stats.proceduralAverageInstancesPerDraw =
                            proceduralDrawCalls > 0u
                                ? (static_cast<f32>(proceduralSubmittedInstances) / static_cast<f32>(proceduralDrawCalls))
                                : 0.0f;
                        terrain->foliage.stats.proceduralActiveTiles = 0;
                        terrain->foliage.stats.proceduralVisibleTiles = 0;
                        terrain->foliage.stats.proceduralDirtyTiles = 0;
                        terrain->foliage.stats.proceduralGeneratedInstances = 0;
                        terrain->foliage.stats.proceduralGenerationCpuMs = terrain->foliage.proceduralGrassStats.generationCpuMs;
                        terrain->foliage.stats.proceduralRenderSubmissionCpuMs = static_cast<f32>(
                            std::chrono::duration<double, std::milli>(
                                std::chrono::high_resolution_clock::now() - proceduralSubmitStart)
                                .count());
                        {
                            u32 activeTiles = 0;
                            u32 visibleTiles = 0;
                            u32 dirtyTiles = 0;
                            for (const auto& [typeIdx, tileMap] : terrain->foliage.proceduralTiles)
                            {
                                (void)typeIdx;
                                for (const auto& [key, tile] : tileMap)
                                {
                                    (void)key;
                                    ++activeTiles;
                                    if (tile.visible)
                                    {
                                        ++visibleTiles;
                                    }
                                    if (tile.dirty)
                                    {
                                        ++dirtyTiles;
                                    }
                                }
                            }
                            terrain->foliage.stats.proceduralActiveTiles = activeTiles;
                            terrain->foliage.stats.proceduralVisibleTiles = visibleTiles;
                            terrain->foliage.stats.proceduralDirtyTiles = dirtyTiles;
                            terrain->foliage.stats.proceduralGeneratedInstances = terrain->foliage.proceduralGrassStats.generatedInstances;
                            terrain->foliage.stats.proceduralGenerationCpuMs = terrain->foliage.proceduralGrassStats.generationCpuMs;
                        }
                    }

                    if (!terrain->foliage.hismTrees.empty())
                    {
                        ZoneScopedN("Editor/TerrainSubmitFoliage");

                        struct SubMeshPrep
                        {
                            u32 indexOffset = 0u;
                            u32 indexCount = 0u;
                            u32 importedSlotIndex = Runtime::MaterialResolver::kInvalidSlotIndex;
                            Asset::AssetID slotMaterialAssetId = Asset::AssetID::Invalid();
                            Scene::MaterialComponent resolvedMaterial{};
                            bool materialResolved = false;
                            bool transparent = false;
                            u64 materialKey = 0ull;
                        };

                        foliageTotalInstances += static_cast<u32>(terrain->foliage.instances.size());
                        grassInstanceCount += terrain->foliage.stats.grassInstanceCount;
                        treeInstanceCount += terrain->foliage.stats.treeInstanceCount;

                        terrain->foliage.stats.visibleCells = 0u;
                        terrain->foliage.stats.visibleGrassCells = 0u;
                        terrain->foliage.stats.visibleGrassInstances = 0u;
                        terrain->foliage.stats.visibleInstances = 0u;
                        terrain->foliage.stats.submittedInstances = 0u;
                        terrain->foliage.stats.culledInstances = 0u;
                        terrain->foliage.stats.foliageDrawCalls = 0u;
                        terrain->foliage.stats.foliageBatches = 0u;
                        terrain->foliage.stats.grassDrawCalls = 0u;
                        terrain->foliage.stats.grassIndirectDrawCalls = 0u;
                        terrain->foliage.stats.grassBatchesSubmitted = 0u;
                        terrain->foliage.stats.instanceBufferUploads = 0u;
                        terrain->foliage.stats.grassInstanceBufferUploads = 0u;
                        terrain->foliage.stats.uploadBytes = 0u;
                        terrain->foliage.stats.grassUploadBytes = 0u;
                        terrain->foliage.stats.shadowCastingInstances = 0u;
                        terrain->foliage.stats.foliageShadowDrawCalls = 0u;
                        terrain->foliage.stats.grassShadowDrawCalls = 0u;
                        terrain->foliage.stats.visibleLeafNodes = 0u;
                        terrain->foliage.stats.uploadedClusterBuffers = 0u;
                        terrain->foliage.stats.hismDrawCalls = 0u;
                        terrain->foliage.stats.hismSubmittedInstances = 0u;
                        terrain->foliage.stats.foliageVisibleClusters = 0u;
                        terrain->foliage.stats.uploadedInstanceBuffersThisFrame = 0u;
                        terrain->foliage.stats.submittedBatches = 0u;
                        terrain->foliage.stats.grassSubmittedInstances = 0u;
                        terrain->foliage.stats.treeSubmittedInstances = 0u;
                        terrain->foliage.stats.cellCullCpuMs = 0.0f;
                        terrain->foliage.stats.submissionCpuMs = 0.0f;
                        terrain->foliage.stats.hismCullCpuMs = 0.0f;
                        terrain->foliage.stats.hismSubmitCpuMs = 0.0f;

                        const u64 terrainRuntimeKey = (static_cast<u64>(entity.generation) << 32ull)
                            | static_cast<u64>(entity.index);
                        static thread_local std::vector<SubMeshPrep> s_subMeshPrepScratch{};
                        std::unordered_map<u64, u32> preparedTextureSlots{};
                        preparedTextureSlots.reserve(terrain->foliage.runtimeTypes.size() * 4u);

                        auto resolveTextureSlot = [&](Asset::AssetID textureAssetId, u32 fallbackIndex) -> u32
                        {
                            if (!textureAssetId.IsValid())
                            {
                                return fallbackIndex;
                            }

                            const u64 textureKey = BuildAssetKey(textureAssetId);
                            const auto cachedSlot = preparedTextureSlots.find(textureKey);
                            if (cachedSlot != preparedTextureSlots.end())
                            {
                                return cachedSlot->second;
                            }

                            u32 resolvedTextureIndex = fallbackIndex;
                            if (!m_materialResolver.TryResolveTextureIndex(textureAssetId, renderer, resolvedTextureIndex))
                            {
                                if (m_assetDatabase != nullptr
                                    && hasProjectRoot
                                    && TryRegisterTextureFromSourceAsset(
                                        m_assetDatabase,
                                        projectRootCStr,
                                        textureAssetId,
                                        renderer,
                                        resolvedTextureIndex))
                                {
                                    m_materialResolver.PrimeTextureSlot(textureAssetId, resolvedTextureIndex);
                                }
                                else
                                {
                                    resolvedTextureIndex = fallbackIndex;
                                }
                            }

                            preparedTextureSlots.emplace(textureKey, resolvedTextureIndex);
                            return resolvedTextureIndex;
                        };

                        double hismCullCpuMsLocal = 0.0;
                        double hismSubmitCpuMsLocal = 0.0;
                        for (u32 typeIndex = 0u; typeIndex < static_cast<u32>(terrain->foliage.runtimeTypes.size()); ++typeIndex)
                        {
                            const auto treeIt = terrain->foliage.hismTrees.find(typeIndex);
                            if (treeIt == terrain->foliage.hismTrees.end())
                            {
                                continue;
                            }

                            Scene::FoliageHISMTree& tree = treeIt->second;
                            if (tree.nodes.empty())
                            {
                                continue;
                            }

                            const Scene::FoliageTypeRuntime& runtimeType = terrain->foliage.runtimeTypes[typeIndex];
                            const Scene::FoliageType& authoredType = terrain->foliage.foliageTypes[typeIndex];
                            if (!runtimeType.enabled || !runtimeType.mesh.IsValid())
                            {
                                continue;
                            }

                            const glm::ivec3 cameraCell = ComputeHismVisibilityCell(
                                activeRenderCameraPosition,
                                runtimeType.renderType == Scene::FoliageRenderType::Grass
                                    ? terrain->foliage.grassCellSize
                                    : terrain->foliage.treeCellSize);
                            const u64 cullSettingsHash = BuildHismCullSettingsHash(
                                runtimeType,
                                hasCameraFrustum,
                                enableFrustumCulling,
                                true);
                            const u64 frustumHash = BuildHismFrustumHash(cameraFrustum, hasCameraFrustum && enableFrustumCulling);
                            Scene::HISMVisibilityCache& visibilityCache = tree.visibilityCache;
                            const bool updateVisibleLeaves =
                                visibilityCache.dirty
                                || visibilityCache.foliageRevision != terrain->foliage.foliageRevision
                                || visibilityCache.lastCameraCell != cameraCell
                                || visibilityCache.cullSettingsHash != cullSettingsHash
                                || visibilityCache.frustumHash != frustumHash;

                            const auto cullStart = std::chrono::high_resolution_clock::now();
                            if (updateVisibleLeaves)
                            {
                                ZoneScopedN("HISMVisibleLeafCacheUpdate");
                                Scene::CullFoliageTree(
                                    tree,
                                    runtimeType,
                                    cameraFrustum,
                                    transform.worldMatrix,
                                    hasCameraFrustum,
                                    enableFrustumCulling,
                                    activeRenderCameraPosition.Glm(),
                                    true,
                                    visibilityCache.visibleLeafNodes);
                                visibilityCache.lastCameraCell = cameraCell;
                                visibilityCache.foliageRevision = terrain->foliage.foliageRevision;
                                visibilityCache.cullSettingsHash = cullSettingsHash;
                                visibilityCache.frustumHash = frustumHash;
                                ++visibilityCache.visibilityRevision;
                                visibilityCache.dirty = false;
                                tree.renderGroupCache.dirty = true;
                            }
                            const auto cullEnd = std::chrono::high_resolution_clock::now();
                            hismCullCpuMsLocal += std::chrono::duration<double, std::milli>(cullEnd - cullStart).count();
                            const std::vector<u32>& visibleLeafNodes = visibilityCache.visibleLeafNodes;

                            terrain->foliage.stats.visibleLeafNodes += static_cast<u32>(visibleLeafNodes.size());
                            terrain->foliage.stats.visibleCells += static_cast<u32>(visibleLeafNodes.size());
                            terrain->foliage.stats.foliageVisibleClusters += static_cast<u32>(visibleLeafNodes.size());
                            if (runtimeType.renderType == Scene::FoliageRenderType::Grass)
                            {
                                terrain->foliage.stats.visibleGrassCells += static_cast<u32>(visibleLeafNodes.size());
                            }

                            const auto submitStart = std::chrono::high_resolution_clock::now();
                            const auto runtimeHandle = m_assetManager->GetAsset<Asset::GenaRuntimeAssetTag>(runtimeType.mesh);
                            const Asset::AssetHandleBase foliageHandle = runtimeHandle.ToBase();
                            if (!foliageHandle.IsValid())
                            {
                                const auto submitEnd = std::chrono::high_resolution_clock::now();
                                hismSubmitCpuMsLocal += std::chrono::duration<double, std::milli>(submitEnd - submitStart).count();
                                continue;
                            }

                            const u64 foliageMeshKey = BuildMeshKey(foliageHandle);
                            Asset::GenaMeshView foliageMeshView{};
                            bool foliageMeshValid = false;
                            const auto cachedMeshView = s_meshViewCache.find(foliageMeshKey);
                            if (cachedMeshView != s_meshViewCache.end())
                            {
                                foliageMeshView = cachedMeshView->second.mesh;
                                foliageMeshValid = cachedMeshView->second.valid;
                            }

                            if (!foliageMeshValid)
                            {
                                const auto stateResult = m_ctx->assetRegistry->GetState(foliageHandle);
                                if (stateResult.IsOk() && stateResult.Value() == Asset::AssetLoadState::Loaded)
                                {
                                    const auto dataResult = m_ctx->assetRegistry->GetBinaryData(foliageHandle);
                                    if (dataResult.IsOk())
                                    {
                                        const Span<const u8> data = dataResult.Value();
                                        if (data.Data() != nullptr && data.Size() > 0)
                                        {
                                            CachedMeshView cached{};
                                            cached.ownedBytes.assign(data.Data(), data.Data() + data.Size());
                                            if (TryParseMeshViewFromOwnedBytes(cached.ownedBytes, cached.mesh, cached.valid))
                                            {
                                                foliageMeshView = cached.mesh;
                                                foliageMeshValid = true;
                                                s_meshViewCache.insert_or_assign(foliageMeshKey, std::move(cached));
                                            }
                                        }
                                    }
                                }
                            }

                            if (!foliageMeshValid || foliageMeshView.indexCount == 0u)
                            {
                                const auto submitEnd = std::chrono::high_resolution_clock::now();
                                hismSubmitCpuMsLocal += std::chrono::duration<double, std::milli>(submitEnd - submitStart).count();
                                continue;
                            }

                            Scene::MeshComponent foliageMesh{};
                            foliageMesh.meshAssetId = runtimeType.mesh;
                            foliageMesh.materialAssetId = authoredType.material;
                            foliageMesh.materialSlots = authoredType.materialSlots;
                            if (foliageMesh.materialSlots.empty() && authoredType.material.IsValid())
                            {
                                foliageMesh.materialSlots.push_back(authoredType.material);
                            }

                            const u32 subMeshCount = foliageMeshView.subMeshCount > 0u ? foliageMeshView.subMeshCount : 1u;
                            ReserveWithDoubling(
                                s_subMeshPrepScratch,
                                subMeshCount,
                                &terrain->foliage.stats.vectorReallocations);
                            s_subMeshPrepScratch.resize(subMeshCount);

                            for (u32 subMeshIndex = 0u; subMeshIndex < subMeshCount; ++subMeshIndex)
                            {
                                SubMeshPrep& prep = s_subMeshPrepScratch[subMeshIndex];
                                prep = {};

                                if (foliageMeshView.subMeshCount > 0u)
                                {
                                    const Asset::GenaMeshSubMesh subMesh = foliageMeshView.GetSubMesh(subMeshIndex);
                                    prep.indexOffset = subMesh.indexOffset;
                                    prep.indexCount = subMesh.indexCount;
                                    prep.importedSlotIndex = subMesh.materialIndex;
                                }
                                else
                                {
                                    prep.indexOffset = 0u;
                                    prep.indexCount = foliageMeshView.indexCount;
                                }

                                prep.slotMaterialAssetId = ResolveFoliageSubMeshMaterialSlot(
                                    foliageMesh.materialSlots,
                                    prep.importedSlotIndex,
                                    Runtime::MaterialResolver::kInvalidSlotIndex,
                                    subMeshIndex,
                                    subMeshCount);

                                if (prep.slotMaterialAssetId.IsValid())
                                {
                                    prep.materialResolved = m_materialResolver.TryResolveMaterialAsset(
                                        prep.slotMaterialAssetId,
                                        prep.resolvedMaterial);
                                    prep.materialKey = BuildAssetKey(prep.slotMaterialAssetId);
                                }
                                else if (foliageMesh.materialAssetId.IsValid())
                                {
                                    prep.materialResolved = m_materialResolver.TryResolveMaterialAsset(
                                        foliageMesh.materialAssetId,
                                        prep.resolvedMaterial);
                                    prep.materialKey = BuildAssetKey(foliageMesh.materialAssetId);
                                }
                                prep.transparent =
                                    prep.materialResolved
                                    && prep.resolvedMaterial.alphaType == Scene::AlphaType::Transparent;
                            }

                            std::array<Asset::AssetID, Render::BindlessMeshDrawDesc::kMaxGrassTextureParameters> grassTextureAssetIds{};
                            for (u32 textureIndex = 0u;
                                 textureIndex < authoredType.grassTextureParameters.size()
                                    && textureIndex < Render::BindlessMeshDrawDesc::kMaxGrassTextureParameters;
                                 ++textureIndex)
                            {
                                grassTextureAssetIds[textureIndex] = authoredType.grassTextureParameters[textureIndex].texture;
                            }

                            const u32 grassShaderAssetHigh = static_cast<u32>(runtimeType.shader.high & 0xFFFFFFFFull);
                            const u32 grassShaderAssetLow = static_cast<u32>(runtimeType.shader.low & 0xFFFFFFFFull);

                            u64 renderStateHash = 0xcbf29ce484222325ull;
                            renderStateHash = HashCombine(renderStateHash, foliageMeshKey);
                            renderStateHash = HashCombine(renderStateHash, BuildAssetKey(runtimeType.mesh));
                            renderStateHash = HashCombine(renderStateHash, BuildAssetKey(runtimeType.material));
                            renderStateHash = HashCombine(renderStateHash, BuildAssetKey(runtimeType.shader));
                            renderStateHash = HashCombine(renderStateHash, runtimeType.castShadows ? 1ull : 0ull);
                            renderStateHash = HashCombine(renderStateHash, static_cast<u64>(runtimeType.renderType));
                            for (u32 subMeshIndex = 0u; subMeshIndex < subMeshCount; ++subMeshIndex)
                            {
                                const SubMeshPrep& prep = s_subMeshPrepScratch[subMeshIndex];
                                renderStateHash = HashCombine(renderStateHash, BuildHismRenderStateHash(
                                    foliageMeshKey,
                                    prep.materialKey,
                                    subMeshIndex,
                                    prep.indexOffset,
                                    prep.indexCount,
                                    runtimeType.shader,
                                    0u,
                                    runtimeType.castShadows));
                            }

                            const u64 terrainTransformHash = BuildMatrixHash(transform.worldMatrix);
                            Scene::HISMRenderGroupCache& groupCache = tree.renderGroupCache;
                            const bool rebuildRenderGroups =
                                groupCache.dirty
                                || groupCache.visibilityRevision != visibilityCache.visibilityRevision
                                || groupCache.foliageRevision != terrain->foliage.foliageRevision
                                || groupCache.terrainTransformHash != terrainTransformHash
                                || groupCache.renderStateHash != renderStateHash;

                            if (rebuildRenderGroups)
                            {
                                ZoneScopedN("HISMRenderGroupBuild");
                                const bool instancesChanged =
                                    groupCache.sharedInstances.empty()
                                    || groupCache.visibilityRevision != visibilityCache.visibilityRevision
                                    || groupCache.foliageRevision != terrain->foliage.foliageRevision
                                    || groupCache.terrainTransformHash != terrainTransformHash;

                                if (instancesChanged)
                                {
                                    ZoneScopedN("HISMSharedInstanceBuild");
                                    groupCache.sharedInstances.clear();
                                    usize mergedInstanceCount = 0u;
                                    for (const u32 leafNodeIndex : visibleLeafNodes)
                                    {
                                        if (leafNodeIndex >= tree.nodes.size())
                                        {
                                            continue;
                                        }

                                        const Scene::FoliageClusterNode& leafNode = tree.nodes[leafNodeIndex];
                                        if (leafNode.leaf && !leafNode.instanceTransforms.empty())
                                        {
                                            mergedInstanceCount += leafNode.instanceTransforms.size();
                                        }
                                    }

                                    ReserveWithDoubling(
                                        groupCache.sharedInstances,
                                        mergedInstanceCount,
                                        &terrain->foliage.stats.vectorReallocations);
                                    for (const u32 leafNodeIndex : visibleLeafNodes)
                                    {
                                        if (leafNodeIndex >= tree.nodes.size())
                                        {
                                            continue;
                                        }

                                        const Scene::FoliageClusterNode& leafNode = tree.nodes[leafNodeIndex];
                                        if (!leafNode.leaf || leafNode.instanceTransforms.empty())
                                        {
                                            continue;
                                        }

                                        for (const Mat4x4& localTransform : leafNode.instanceTransforms)
                                        {
                                            groupCache.sharedInstances.push_back(transform.worldMatrix * localTransform);
                                        }
                                    }

                                    groupCache.instanceContentRevision = terrain->foliage.nextHismUploadRevision++;
                                }

                                groupCache.groups.clear();
                                ReserveWithDoubling(groupCache.groups, subMeshCount, &terrain->foliage.stats.vectorReallocations);

                                for (u32 subMeshIndex = 0u; subMeshIndex < subMeshCount; ++subMeshIndex)
                                {
                                    const SubMeshPrep& prep = s_subMeshPrepScratch[subMeshIndex];
                                    if (prep.indexCount == 0u || groupCache.sharedInstances.empty())
                                    {
                                        continue;
                                    }

                                    Scene::HISMRenderGroup group{};
                                    group.groupKey = BuildHismRenderStateHash(
                                        foliageMeshKey,
                                        prep.materialKey,
                                        subMeshIndex,
                                        prep.indexOffset,
                                        prep.indexCount,
                                        runtimeType.shader,
                                        0u,
                                        runtimeType.castShadows);
                                    group.batchKey = HashCombine(HashCombine(terrainRuntimeKey, static_cast<u64>(typeIndex + 1u)), group.groupKey);
                                    group.subMeshIndex = subMeshIndex;
                                    group.indexOffset = prep.indexOffset;
                                    group.indexCount = prep.indexCount;
                                    group.lod = 0u;
                                    group.castShadows = runtimeType.castShadows;
                                    group.grassRenderEnabled = (runtimeType.renderType == Scene::FoliageRenderType::Grass);
                                    group.uploadRevision = groupCache.instanceContentRevision;
                                    ReserveWithDoubling(group.visibleLeafNodes, visibleLeafNodes.size(), &terrain->foliage.stats.vectorReallocations);

                                    for (const u32 leafNodeIndex : visibleLeafNodes)
                                    {
                                        if (leafNodeIndex >= tree.nodes.size())
                                        {
                                            continue;
                                        }

                                        const Scene::FoliageClusterNode& leafNode = tree.nodes[leafNodeIndex];
                                        if (!leafNode.leaf || leafNode.instanceTransforms.empty())
                                        {
                                            continue;
                                        }

                                        group.visibleLeafNodes.push_back(leafNodeIndex);
                                    }

                                    groupCache.groups.push_back(std::move(group));
                                }

                                groupCache.visibilityRevision = visibilityCache.visibilityRevision;
                                groupCache.foliageRevision = terrain->foliage.foliageRevision;
                                groupCache.terrainTransformHash = terrainTransformHash;
                                groupCache.renderStateHash = renderStateHash;
                                groupCache.dirty = false;
                            }

                            for (const u32 leafNodeIndex : visibleLeafNodes)
                            {
                                if (leafNodeIndex >= tree.nodes.size())
                                {
                                    continue;
                                }

                                Scene::FoliageClusterNode& leafNode = tree.nodes[leafNodeIndex];
                                if (!leafNode.leaf || leafNode.instanceTransforms.empty())
                                {
                                    continue;
                                }

                                const u32 leafInstanceCount = static_cast<u32>(leafNode.instanceTransforms.size());
                                terrain->foliage.stats.visibleInstances += leafInstanceCount;
                                terrain->foliage.stats.submittedInstances += leafInstanceCount;
                                terrain->foliage.stats.hismSubmittedInstances += leafInstanceCount;
                                if (runtimeType.castShadows)
                                {
                                    terrain->foliage.stats.shadowCastingInstances += leafInstanceCount;
                                }

                                if (runtimeType.renderType == Scene::FoliageRenderType::Grass)
                                {
                                    terrain->foliage.stats.visibleGrassInstances += leafInstanceCount;
                                    terrain->foliage.stats.grassSubmittedInstances += leafInstanceCount;
                                }
                                else
                                {
                                    terrain->foliage.stats.treeSubmittedInstances += leafInstanceCount;
                                }

                                if (leafNode.dirty)
                                {
                                    ZoneScopedN("HISMInstanceBufferUpload");
                                    const u64 uploadBytes = sizeof(Mat4x4) * static_cast<u64>(leafNode.instanceTransforms.size());
                                    leafNode.dirty = false;
                                    ++terrain->foliage.stats.instanceBufferUploads;
                                    ++terrain->foliage.stats.uploadedClusterBuffers;
                                    ++terrain->foliage.stats.uploadedInstanceBuffersThisFrame;
                                    terrain->foliage.stats.uploadBytes += uploadBytes;
                                    if (runtimeType.renderType == Scene::FoliageRenderType::Grass)
                                    {
                                        ++terrain->foliage.stats.grassInstanceBufferUploads;
                                        terrain->foliage.stats.grassUploadBytes += uploadBytes;
                                    }
                                }
                            }

                            for (const Scene::HISMRenderGroup& group : groupCache.groups)
                            {
                                if (group.subMeshIndex >= s_subMeshPrepScratch.size() || groupCache.sharedInstances.empty())
                                {
                                    continue;
                                }

                                const SubMeshPrep& prep = s_subMeshPrepScratch[group.subMeshIndex];
                                    Render::FoliageHismDrawDesc draw{};
                                    draw.batchKey = group.batchKey;
                                    draw.uploadRevision = group.uploadRevision;
                                    draw.meshHandle = static_cast<u64>(foliageHandle.index);
                                    draw.materialHandle = prep.slotMaterialAssetId.low;
                                    draw.shaderHandle = runtimeType.shader.low;
                                    draw.meshKey = foliageMeshKey;
                                    draw.vertexData = foliageMeshView.vertexData;
                                    draw.indexData = foliageMeshView.indexData;
                                    draw.vertexStride = foliageMeshView.vertexStride;
                                    draw.indexElementSize = foliageMeshView.indexElementSize;
                                    draw.indexCount = group.indexCount;
                                    draw.firstIndex = group.indexOffset;
                                    draw.castShadows = group.castShadows;
                                    draw.instances = Span<const Mat4x4>(
                                        groupCache.sharedInstances.data(),
                                        groupCache.sharedInstances.size());

                                    if (prep.materialResolved)
                                    {
                                        draw.textureIndex = ResolveMaterialTextureIndex(prep.resolvedMaterial, renderer);
                                        draw.baseColor = prep.resolvedMaterial.baseColor;
                                        draw.materialType = static_cast<Render::FoliageHismDrawDesc::MaterialType>(prep.resolvedMaterial.materialType);
                                        draw.roughness = prep.resolvedMaterial.roughness;
                                        draw.specular = prep.resolvedMaterial.specular;
                                        draw.metallic = prep.resolvedMaterial.metallic;
                                        draw.twoSided = prep.resolvedMaterial.twoSided;
                                        draw.alphaType = static_cast<Render::FoliageHismDrawDesc::AlphaType>(prep.resolvedMaterial.alphaType);
                                        draw.alphaCutoff = prep.resolvedMaterial.alphaCutoff;
                                        draw.uvType = static_cast<Render::FoliageHismDrawDesc::UVType>(prep.resolvedMaterial.uvType);
                                        draw.uvTiling = prep.resolvedMaterial.uvTiling;
                                        draw.uvOffset = prep.resolvedMaterial.uvOffset;
                                        draw.uvScrollSpeed = prep.resolvedMaterial.uvScrollSpeed;
                                        draw.uvRotationSpeed = prep.resolvedMaterial.uvRotationSpeed;
                                        draw.emissiveColor = prep.resolvedMaterial.emissiveColor;
                                        draw.emissiveIntensity = prep.resolvedMaterial.emissiveIntensity;
                                        draw.emissiveTextureIndex = ResolveEmissiveTextureIndex(prep.resolvedMaterial, renderer);
                                        draw.windEnabled = prep.resolvedMaterial.windEnabled;
                                        draw.windDistributionType = static_cast<Render::FoliageHismDrawDesc::WindDistributionType>(prep.resolvedMaterial.windDistributionType);
                                        draw.windAmplitude = prep.resolvedMaterial.windAmplitude;
                                        draw.windFrequency = prep.resolvedMaterial.windFrequency;
                                        draw.windStiffness = prep.resolvedMaterial.windStiffness;
                                        draw.windGustStrength = prep.resolvedMaterial.windGustStrength;
                                        draw.foliageGradientEnabled = prep.resolvedMaterial.foliageGradientEnabled;
                                        draw.foliageRootColor = prep.resolvedMaterial.foliageRootColor;
                                        draw.foliageTipColor = prep.resolvedMaterial.foliageTipColor;
                                        draw.foliageGradientStrength = prep.resolvedMaterial.foliageGradientStrength;
                                        draw.foliageAlbedoInfluence = prep.resolvedMaterial.foliageAlbedoInfluence;
                                    }

                                    draw.grassRenderEnabled = (runtimeType.renderType == Scene::FoliageRenderType::Grass);
                                    draw.grassShaderAssetHigh = grassShaderAssetHigh;
                                    draw.grassShaderAssetLow = grassShaderAssetLow;
                                    draw.grassFloatCount = std::min(
                                        static_cast<u32>(authoredType.grassFloatParameters.size()),
                                        Render::BindlessMeshDrawDesc::kMaxGrassFloatParameters);
                                    for (u32 floatIndex = 0u; floatIndex < draw.grassFloatCount; ++floatIndex)
                                    {
                                        draw.grassFloatValues[floatIndex] = authoredType.grassFloatParameters[floatIndex].value;
                                    }
                                    draw.grassVectorCount = std::min(
                                        static_cast<u32>(authoredType.grassVectorParameters.size()),
                                        Render::BindlessMeshDrawDesc::kMaxGrassVectorParameters);
                                    for (u32 vectorIndex = 0u; vectorIndex < draw.grassVectorCount; ++vectorIndex)
                                    {
                                        const glm::vec4 value = authoredType.grassVectorParameters[vectorIndex].value;
                                        draw.grassVectorValues[vectorIndex] = Vec4(value.x, value.y, value.z, value.w);
                                    }
                                    draw.grassTextureCount = std::min(
                                        static_cast<u32>(authoredType.grassTextureParameters.size()),
                                        Render::BindlessMeshDrawDesc::kMaxGrassTextureParameters);
                                    for (u32 textureIndex = 0u; textureIndex < draw.grassTextureCount; ++textureIndex)
                                    {
                                        draw.grassTextureIndices[textureIndex] = resolveTextureSlot(
                                            grassTextureAssetIds[textureIndex],
                                            Genesis::kInvalidIndex);
                                    }

                                    renderer.SubmitFoliageHismDraw(draw);

                                    ++terrain->foliage.stats.foliageDrawCalls;
                                    ++terrain->foliage.stats.foliageBatches;
                                    ++terrain->foliage.stats.submittedBatches;
                                    ++terrain->foliage.stats.hismDrawCalls;
                                    if (runtimeType.castShadows)
                                    {
                                        ++terrain->foliage.stats.foliageShadowDrawCalls;
                                    }
                                    if (draw.grassRenderEnabled)
                                    {
                                        ++terrain->foliage.stats.grassDrawCalls;
                                        ++terrain->foliage.stats.grassIndirectDrawCalls;
                                        ++terrain->foliage.stats.grassBatchesSubmitted;
                                        if (runtimeType.castShadows)
                                        {
                                            ++terrain->foliage.stats.grassShadowDrawCalls;
                                        }
                                    }
                            }

                            const auto submitEnd = std::chrono::high_resolution_clock::now();
                            hismSubmitCpuMsLocal += std::chrono::duration<double, std::milli>(submitEnd - submitStart).count();
                        }

                        terrain->foliage.stats.cellCullCpuMs = static_cast<f32>(hismCullCpuMsLocal);
                        terrain->foliage.stats.hismCullCpuMs = static_cast<f32>(hismCullCpuMsLocal);
                        terrain->foliage.stats.hismSubmitCpuMs = static_cast<f32>(hismSubmitCpuMsLocal);
                        terrain->foliage.stats.submissionCpuMs = terrain->foliage.stats.hismSubmitCpuMs;
                        terrain->foliage.stats.grassSubmissionCpuMs = terrain->foliage.stats.hismSubmitCpuMs;
                        terrain->foliage.stats.culledInstances =
                            (terrain->foliage.stats.totalInstances > terrain->foliage.stats.visibleInstances)
                            ? (terrain->foliage.stats.totalInstances - terrain->foliage.stats.visibleInstances)
                            : 0u;
                        terrain->foliage.stats.foliageCpuTimeMs =
                            terrain->foliage.stats.foliageUpdateCpuMs
                            + terrain->foliage.stats.hismCullCpuMs
                            + terrain->foliage.stats.hismSubmitCpuMs;

                        foliageVisibleInstances += terrain->foliage.stats.visibleInstances;
                        foliageCulledInstances += terrain->foliage.stats.culledInstances;
                        foliageDrawCalls += terrain->foliage.stats.foliageDrawCalls;
                        foliageBatches += terrain->foliage.stats.foliageBatches;
                        foliageCellsTotal += terrain->foliage.stats.totalClusterNodes;
                        grassCellsTotal += terrain->foliage.stats.grassCellsTotal;
                        foliageCellsVisible += terrain->foliage.stats.visibleCells;
                        grassCellsVisible += terrain->foliage.stats.visibleGrassCells;
                        grassCellsChecked += terrain->foliage.stats.grassCellsChecked;
                        dirtyFoliageCells += terrain->foliage.stats.foliageDirtyClusters;
                        foliageCellBatchesRebuilt += terrain->foliage.stats.rebuiltCellBatches;
                        grassCellBatchesRebuilt += terrain->foliage.stats.rebuiltGrassBatches;
                        visibleGrassInstances += terrain->foliage.stats.visibleGrassInstances;
                        grassInstancesSubmitted += terrain->foliage.stats.grassSubmittedInstances;
                        grassInstancesSkippedByCellCulling += terrain->foliage.stats.culledInstances;
                        foliageInstanceBufferUploads += terrain->foliage.stats.instanceBufferUploads;
                        grassInstanceBufferUploads += terrain->foliage.stats.grassInstanceBufferUploads;
                        foliageUploadBytes += terrain->foliage.stats.uploadBytes;
                        grassUploadBytes += terrain->foliage.stats.grassUploadBytes;
                        foliageVectorReallocations += terrain->foliage.stats.vectorReallocations;
                        foliageDescriptorUpdates += terrain->foliage.stats.descriptorUpdates;
                        foliageMaterialBinds += terrain->foliage.stats.materialBinds;
                        foliageShaderBinds += terrain->foliage.stats.shaderBinds;
                        grassSortingCount += terrain->foliage.stats.grassSortingCount;
                        grassCollisionRegistrations += terrain->foliage.stats.grassCollisionRegistrations;
                        grassRaycastRegistrations += terrain->foliage.stats.grassRaycastRegistrations;
                        grassDebugRowsDrawn += terrain->foliage.stats.grassDebugRowsDrawn;
                        shadowCastingFoliageInstances += terrain->foliage.stats.shadowCastingInstances;
                        foliageShadowDrawCalls += terrain->foliage.stats.foliageShadowDrawCalls;
                        grassShadowDrawCalls += terrain->foliage.stats.grassShadowDrawCalls;
                        foliageTypeCount += terrain->foliage.stats.foliageTypeCount;
                        foliageHismTreeCount += terrain->foliage.stats.hismTreeCount;
                        foliageClusterNodeCount += terrain->foliage.stats.totalClusterNodes;
                        foliageVisibleLeafNodes += terrain->foliage.stats.visibleLeafNodes;
                        foliageUploadedClusterBuffers += terrain->foliage.stats.uploadedClusterBuffers;
                        foliageHismDrawCalls += terrain->foliage.stats.hismDrawCalls;
                        foliageHismSubmittedInstances += terrain->foliage.stats.hismSubmittedInstances;
                        foliageVisibleClusters += terrain->foliage.stats.foliageVisibleClusters;
                        foliageDirtyClusters += terrain->foliage.stats.foliageDirtyClusters;
                        foliageRebuiltClustersThisFrame += terrain->foliage.stats.rebuiltClustersThisFrame;
                        foliageUploadedInstanceBuffersThisFrame += terrain->foliage.stats.uploadedInstanceBuffersThisFrame;
                        foliageSubmittedBatches += terrain->foliage.stats.submittedBatches;
                        foliageSubmittedInstances += terrain->foliage.stats.submittedInstances;
                        foliageGrassSubmittedInstances += terrain->foliage.stats.grassSubmittedInstances;
                        foliageTreeSubmittedInstances += terrain->foliage.stats.treeSubmittedInstances;
                        foliageCpuTimeMs += terrain->foliage.stats.foliageCpuTimeMs;
                        foliageCellCullCpuMs += terrain->foliage.stats.cellCullCpuMs;
                        foliageBatchRebuildCpuMs += terrain->foliage.stats.batchRebuildCpuMs;
                        foliageInstanceUploadCpuMs += terrain->foliage.stats.instanceUploadCpuMs;
                        foliageSubmissionCpuMs += terrain->foliage.stats.submissionCpuMs;
                        foliageHismCullCpuMs += terrain->foliage.stats.hismCullCpuMs;
                        foliageHismSubmitCpuMs += terrain->foliage.stats.hismSubmitCpuMs;
                        foliagePaintingCpuMs += terrain->foliage.stats.paintingCpuMs;
                        foliageEraseQueryCpuMs += terrain->foliage.stats.eraseQueryCpuMs;
                    }

                    return;
                }

                Asset::AssetHandleBase handle = Asset::AssetHandleBase::Invalid();
                const bool usingBuiltInPrimitiveMesh = !mesh.meshAssetId.IsValid();
                Asset::AssetID sourceMeshAssetId = mesh.meshAssetId;

                if (mesh.meshAssetId.IsValid())
                {
                    if (m_assetManager == nullptr || m_assetDatabase == nullptr)
                    {
                        return;
                    }

                    const Asset::AssetDescriptor* descriptor = m_assetDatabase->FindByID(mesh.meshAssetId);
                    if (descriptor == nullptr)
                    {
                        return;
                    }

                    const std::vector<Asset::MeshLOD> meshLods = BuildEffectiveMeshLods(*descriptor);
                    if (meshLods.empty())
                    {
                        return;
                    }

                    std::vector<float> lodDistances{};
                    lodDistances.reserve(meshLods.size());
                    for (const Asset::MeshLOD& lod : meshLods)
                    {
                        lodDistances.push_back(std::max(lod.distance, 0.0f));
                    }

                    const u32 maxLod = static_cast<u32>(meshLods.size() - 1u);
                    const u32 currentLod = std::min(mesh.currentLOD, maxLod);
                    u32 selectedLod = currentLod;

                    if (mesh.previewLOD >= 0)
                    {
                        selectedLod = std::min(static_cast<u32>(mesh.previewLOD), maxLod);
                    }
                    else if (!mesh.enableLOD)
                    {
                        selectedLod = 0u;
                    }
                    else
                    {
                        const Vec3 meshCenter = transform.worldMatrix.TransformPoint(Vec3::Zero());
                        const f32 distance = glm::length(activeRenderCameraPosition - meshCenter);
                        selectedLod = Scene::SelectLODByDistance(
                            lodDistances,
                            distance,
                            currentLod,
                            mesh.lodHysteresis);
                    }

                    bool resolved = false;
                    for (i32 lodIndex = static_cast<i32>(selectedLod); lodIndex >= 0; --lodIndex)
                    {
                        const Asset::AssetID candidateAsset = meshLods[static_cast<usize>(lodIndex)].mesh;
                        if (!candidateAsset.IsValid())
                        {
                            continue;
                        }

                        const auto runtimeHandle = m_assetManager->GetAsset<Asset::GenaRuntimeAssetTag>(candidateAsset);
                        const Asset::AssetHandleBase candidateHandle = runtimeHandle.ToBase();
                        if (!candidateHandle.IsValid())
                        {
                            continue;
                        }

                        handle = candidateHandle;
                        mesh.currentLOD = static_cast<u32>(lodIndex);
                        sourceMeshAssetId = candidateAsset;
                        resolved = true;
                        break;
                    }

                    if (!resolved)
                    {
                        return;
                    }
                }
                else
                {
                    handle = GetPrimitiveMeshHandle(*m_ctx, mesh.geometryType);
                }

                submitResolvedMeshHandle(handle, usingBuiltInPrimitiveMesh, sourceMeshAssetId);
            });

        if (activeRenderSettings != nullptr)
        {
            activeRenderSettings->terrainTotalChunks = terrainTotalChunks;
            activeRenderSettings->terrainVisibleChunks = terrainVisibleChunks;
            activeRenderSettings->terrainSubmittedChunks = terrainSubmittedChunks;
            activeRenderSettings->terrainCulledChunks = terrainCulledChunks;
            activeRenderSettings->terrainSubmittedDraws = terrainSubmittedDraws;
            activeRenderSettings->terrainBatchCount = terrainBatchCount;
            activeRenderSettings->terrainPipelineBinds = terrainPipelineBinds;
            activeRenderSettings->terrainMaterialBinds = terrainMaterialBinds;
            activeRenderSettings->terrainDescriptorBinds = terrainDescriptorBinds;
            activeRenderSettings->terrainIndexBufferBinds = terrainIndexBufferBinds;
            activeRenderSettings->terrainVertexBufferBinds = terrainVertexBufferBinds;
            activeRenderSettings->terrainSubmittedTriangles = terrainSubmittedTriangles;
            activeRenderSettings->terrainSubmittedVertices = terrainSubmittedVertices;
            activeRenderSettings->terrainLodDistribution = terrainLodDistribution;
            activeRenderSettings->foliageTotalInstances = foliageTotalInstances;
            activeRenderSettings->foliageVisibleInstances = foliageVisibleInstances;
            activeRenderSettings->foliageCulledInstances = foliageCulledInstances;
            activeRenderSettings->foliageDrawCalls = foliageDrawCalls;
            activeRenderSettings->foliageBatches = foliageBatches;
            activeRenderSettings->foliageCellsTotal = foliageCellsTotal;
            activeRenderSettings->grassCellsTotal = grassCellsTotal;
            activeRenderSettings->foliageCellsVisible = foliageCellsVisible;
            activeRenderSettings->grassCellsVisible = grassCellsVisible;
            activeRenderSettings->grassCellsChecked = grassCellsChecked;
            activeRenderSettings->dirtyFoliageCells = dirtyFoliageCells;
            activeRenderSettings->foliageCellBatchesRebuilt = foliageCellBatchesRebuilt;
            activeRenderSettings->grassCellBatchesRebuilt = grassCellBatchesRebuilt;
            activeRenderSettings->grassInstanceCount = grassInstanceCount;
            activeRenderSettings->visibleGrassInstances = visibleGrassInstances;
            activeRenderSettings->treeInstanceCount = treeInstanceCount;
            activeRenderSettings->grassInstancesSubmitted = grassInstancesSubmitted;
            activeRenderSettings->grassInstancesSkippedByCellCulling = grassInstancesSkippedByCellCulling;
            activeRenderSettings->foliageInstanceBufferUploads = foliageInstanceBufferUploads;
            activeRenderSettings->grassInstanceBufferUploads = grassInstanceBufferUploads;
            activeRenderSettings->foliageUploadBytes = foliageUploadBytes;
            activeRenderSettings->grassUploadBytes = grassUploadBytes;
            activeRenderSettings->foliageVectorReallocations = foliageVectorReallocations;
            activeRenderSettings->foliageDescriptorUpdates = foliageDescriptorUpdates;
            activeRenderSettings->foliageMaterialBinds = foliageMaterialBinds;
            activeRenderSettings->foliageShaderBinds = foliageShaderBinds;
            activeRenderSettings->grassSortingCount = grassSortingCount;
            activeRenderSettings->grassCollisionRegistrations = grassCollisionRegistrations;
            activeRenderSettings->grassRaycastRegistrations = grassRaycastRegistrations;
            activeRenderSettings->grassDebugRowsDrawn = grassDebugRowsDrawn;
            activeRenderSettings->shadowCastingFoliageInstances = shadowCastingFoliageInstances;
            activeRenderSettings->foliageShadowDrawCalls = foliageShadowDrawCalls;
            activeRenderSettings->grassShadowDrawCalls = grassShadowDrawCalls;
            activeRenderSettings->foliageTypeCount = foliageTypeCount;
            activeRenderSettings->foliageHismTreeCount = foliageHismTreeCount;
            activeRenderSettings->foliageClusterNodeCount = foliageClusterNodeCount;
            activeRenderSettings->foliageVisibleLeafNodes = foliageVisibleLeafNodes;
            activeRenderSettings->foliageUploadedClusterBuffers = foliageUploadedClusterBuffers;
            activeRenderSettings->foliageHismDrawCalls = foliageHismDrawCalls;
            activeRenderSettings->foliageHismSubmittedInstances = foliageHismSubmittedInstances;
            activeRenderSettings->foliageVisibleClusters = foliageVisibleClusters;
            activeRenderSettings->foliageDirtyClusters = foliageDirtyClusters;
            activeRenderSettings->foliageRebuiltClustersThisFrame = foliageRebuiltClustersThisFrame;
            activeRenderSettings->foliageUploadedInstanceBuffersThisFrame = foliageUploadedInstanceBuffersThisFrame;
            activeRenderSettings->foliageSubmittedBatches = foliageSubmittedBatches;
            activeRenderSettings->foliageSubmittedInstances = foliageSubmittedInstances;
            activeRenderSettings->foliageGrassSubmittedInstances = foliageGrassSubmittedInstances;
            activeRenderSettings->foliageTreeSubmittedInstances = foliageTreeSubmittedInstances;
            activeRenderSettings->foliageCpuTimeMs = foliageCpuTimeMs;
            activeRenderSettings->foliageCellCullCpuMs = foliageCellCullCpuMs;
            activeRenderSettings->foliageBatchRebuildCpuMs = foliageBatchRebuildCpuMs;
            activeRenderSettings->foliageInstanceUploadCpuMs = foliageInstanceUploadCpuMs;
            activeRenderSettings->foliageSubmissionCpuMs = foliageSubmissionCpuMs;
            activeRenderSettings->foliageHismCullCpuMs = foliageHismCullCpuMs;
            activeRenderSettings->foliageHismSubmitCpuMs = foliageHismSubmitCpuMs;
            activeRenderSettings->foliagePaintingCpuMs = foliagePaintingCpuMs;
            activeRenderSettings->foliageEraseQueryCpuMs = foliageEraseQueryCpuMs;
            if (m_ctx->renderer != nullptr)
            {
                const Render::BindlessMeshStats bindlessStats =
                    m_ctx->renderer->GetLastFrameBindlessMeshStats();
                const Render::RendererFrameDiagnostics rendererDiag =
                    m_ctx->renderer->GetLastFrameDiagnostics();
                activeRenderSettings->bindlessTotalSubmittedItems = bindlessStats.totalSubmittedMeshItems;
                activeRenderSettings->bindlessStaticMeshItems = bindlessStats.staticMeshItems;
                activeRenderSettings->bindlessTerrainItems = bindlessStats.terrainItems;
                activeRenderSettings->bindlessFoliageItems = bindlessStats.foliageItems;
                activeRenderSettings->bindlessGrassItems = bindlessStats.grassItems;
                activeRenderSettings->bindlessDrawCalls = bindlessStats.drawCalls;
                activeRenderSettings->bindlessPipelineBinds = bindlessStats.pipelineBindCount;
                activeRenderSettings->bindlessVertexIndexBufferBinds = bindlessStats.vertexIndexBufferBindCount;
                activeRenderSettings->bindlessSortTimeMs = bindlessStats.sortTimeMs;
                activeRenderSettings->bindlessMaterialLookupTimeMs = bindlessStats.materialLookupTimeMs;
                activeRenderSettings->bindlessDescriptorLookupTimeMs = bindlessStats.descriptorLookupTimeMs;

                activeRenderSettings->diagCommandBuffersSubmitted = rendererDiag.commandBuffersSubmitted;
                activeRenderSettings->diagRenderQueuesSubmitted = rendererDiag.renderQueuesSubmitted;
                activeRenderSettings->diagDrawCallsSubmitted = rendererDiag.drawCallsSubmitted;
                activeRenderSettings->diagDescriptorSetsAllocated = rendererDiag.descriptorSetsAllocated;
                activeRenderSettings->diagDescriptorSetsUpdated = rendererDiag.descriptorSetsUpdated;
                activeRenderSettings->diagBuffersCreated = rendererDiag.buffersCreated;
                activeRenderSettings->diagBuffersDestroyed = rendererDiag.buffersDestroyed;
                activeRenderSettings->diagTexturesCreated = rendererDiag.texturesCreated;
                activeRenderSettings->diagTexturesDestroyed = rendererDiag.texturesDestroyed;
                activeRenderSettings->diagStagingUploads = rendererDiag.stagingUploads;
                activeRenderSettings->diagDeletionQueueSize = rendererDiag.deletionQueueSize;
                activeRenderSettings->diagFramesInFlight = rendererDiag.framesInFlight;
                activeRenderSettings->diagFrameFenceWaitMs = rendererDiag.frameFenceWaitTimeMs;
                activeRenderSettings->diagAcquireImageMs = rendererDiag.acquireImageTimeMs;
                activeRenderSettings->diagPresentMs = rendererDiag.presentTimeMs;
                activeRenderSettings->diagGpuFrameMs = rendererDiag.gpuFrameTimeMs;
                activeRenderSettings->diagCpuFrameMs = rendererDiag.cpuFrameTimeMs;
            }
        }

        auto tryResolvePrimitiveMesh = [&](Scene::MeshGeometryType primitiveType,
                                           Asset::GenaMeshView& outMeshView,
                                           u64& outMeshKey) -> bool
        {
            outMeshView = Asset::GenaMeshView{};
            outMeshKey = 0;

            const Asset::AssetHandleBase handle = GetPrimitiveMeshHandle(*m_ctx, primitiveType);
            if (!handle.IsValid())
            {
                return false;
            }

            const u32 primitiveIndex = static_cast<u32>(primitiveType);
            if (primitiveIndex >= kBuiltInPrimitiveCount)
            {
                return false;
            }

            auto& cached = primitiveMeshCache[primitiveIndex];
            if (!cached.resolved)
            {
                cached.resolved = true;
                const auto stateResult = m_ctx->assetRegistry->GetState(handle);
                if (stateResult.IsOk() && stateResult.Value() == Asset::AssetLoadState::Loaded)
                {
                    const auto dataResult = m_ctx->assetRegistry->GetBinaryData(handle);
                    if (dataResult.IsOk())
                    {
                        const Span<const u8> data = dataResult.Value();
                        if (data.Data() != nullptr && data.Size() > 0)
                        {
                            cached.ownedBytes.assign(data.Data(), data.Data() + data.Size());
                            (void)TryParseMeshViewFromOwnedBytes(cached.ownedBytes, cached.mesh, cached.valid);
                        }
                    }
                }
            }

            if (!cached.valid || cached.mesh.indexCount == 0)
            {
                return false;
            }

            outMeshView = cached.mesh;
            outMeshKey = BuildMeshKey(handle);
            return true;
        };

        if (m_preferences.showGrid)
        {
            const f32 gridSize = std::max(m_preferences.gridSize, 1.0f);
            const f32 gridSpacing = std::max(m_preferences.gridSpacing, 0.05f);

            static f32 s_lastGridSize = -1.0f;
            static f32 s_lastGridSpacing = -1.0f;
            static bool s_gridMeshReady = false;
            static bool s_gridMeshWarned = false;

            const bool needsRebuild =
                !s_gridMeshReady
                || std::fabs(s_lastGridSize - gridSize) > 0.0001f
                || std::fabs(s_lastGridSpacing - gridSpacing) > 0.0001f;

            if (needsRebuild)
            {
                std::vector<Vec3> gridVertices{};
                std::vector<u16> gridIndices{};
                const bool built = BuildWireGridMesh(gridSize, gridSpacing, gridVertices, gridIndices);

                if (built && renderer.InitializeEditorWireMesh(
                    Render::EditorWirePrimitive::Grid,
                    Render::EditorWireMeshDesc{
                        .vertices = Span<const Vec3>(gridVertices.data(), gridVertices.size()),
                        .indices = Span<const u16>(gridIndices.data(), gridIndices.size()),
                    }))
                {
                    s_gridMeshReady = true;
                    s_lastGridSize = gridSize;
                    s_lastGridSpacing = gridSpacing;
                    s_gridMeshWarned = false;
                }
                else if (!s_gridMeshWarned)
                {
                    GEN_LOG_WARN(kLogCategory, "[EditorApp] Failed to initialize editor wire grid mesh");
                    s_gridMeshWarned = true;
                }
            }

            if (s_gridMeshReady)
            {
                renderer.SubmitEditorWireDraw(Render::EditorWireDrawDesc{
                    .primitive = Render::EditorWirePrimitive::Grid,
                    .transform = Mat4x4::Translation(Vec3(0.0f, -0.001f, 0.0f)),
                    .color = m_preferences.gridColor,
                });
            }
        }

        u32 defaultSoftParticleTextureIndex = 0;
        const bool hasDefaultSoftParticleTexture =
            EnsureDefaultSoftParticleTexture(renderer, defaultSoftParticleTextureIndex);

        std::unordered_set<u64> activeParticleEmitterKeys{};
        ECS::Query<ECS::Read<Scene::ParticleSystemComponent>, ECS::Read<Scene::TransformComponent>> particleQuery(*ctx.registry);
        particleQuery.ForEachWithEntity(
            [&, this](ECS::Entity entity,
                      const Scene::ParticleSystemComponent& particleSystem,
                      const Scene::TransformComponent& transform)
        {
            if (!Scene::IsEntityActiveInHierarchy(entity, *ctx.registry))
            {
                return;
            }

            const u64 emitterKey = BuildParticleEmitterRuntimeKey(entity);
            activeParticleEmitterKeys.insert(emitterKey);

            ParticleEmitterRuntimeState& state = s_particleEmitterRuntimeStates[emitterKey];
            UpdateParticleEmitterRuntimeState(particleSystem, transform, dtF, state);

            const bool renderAsBillboard = particleSystem.renderType == Scene::ParticleRenderType::Billboard;
            const Scene::MeshGeometryType primitiveType = renderAsBillboard
                ? Scene::MeshGeometryType::Plane
                : particleSystem.meshGeometryType;

            Asset::GenaMeshView particleMeshView{};
            u64 particleMeshKey = 0;
            if (!tryResolvePrimitiveMesh(primitiveType, particleMeshView, particleMeshKey))
            {
                return;
            }

            Scene::MaterialComponent resolvedMaterial{};
            bool hasResolvedMaterial = false;
            if (particleSystem.spriteMaterialAssetId.IsValid())
            {
                hasResolvedMaterial = m_materialResolver.TryResolveMaterialAsset(
                    particleSystem.spriteMaterialAssetId,
                    resolvedMaterial);
            }

            for (const RuntimeParticleInstance& particle : state.aliveParticles)
            {
                const f32 safeLifetime = std::max(particle.lifetime, 0.01f);
                const f32 lifeT = std::clamp(particle.age / safeLifetime, 0.0f, 1.0f);
                const f32 particleSize = std::max(
                    0.001f,
                    particle.startSize + ((particle.endSize - particle.startSize) * lifeT));

                const Vec3 worldPosition = particle.localSpace
                    ? transform.worldMatrix.TransformPoint(particle.position)
                    : particle.position;

                if (enableFrustumCulling && hasCameraFrustum)
                {
                    const f32 particleRadius = std::max(0.01f, particleSize * 0.5f);
                    if (cameraFrustum.TestSphere(worldPosition, particleRadius) == FrustumResult::Outside)
                    {
                        continue;
                    }
                }

                const Vec4 lifeColor = Vec4::Lerp(particle.startColor, particle.endColor, lifeT);

                Render::BindlessMeshDrawDesc particleDraw{};
                particleDraw.meshKey = particleMeshKey;
                particleDraw.vertexData = particleMeshView.vertexData;
                particleDraw.indexData = particleMeshView.indexData;
                particleDraw.vertexStride = particleMeshView.vertexStride;
                particleDraw.indexElementSize = particleMeshView.indexElementSize;
                particleDraw.indexOffset = 0;
                particleDraw.indexCount = particleMeshView.indexCount;
                particleDraw.model = renderAsBillboard
                    ? BuildBillboardPlaneModel(worldPosition, particleSize, activeRenderCameraPosition)
                    : Mat4x4::TRS(worldPosition, Quat::Identity(), Vec3(particleSize));
                particleDraw.baseColor = lifeColor;
                particleDraw.baseColor.w = Clamp(particleDraw.baseColor.w, 0.0f, 1.0f);
                particleDraw.materialType = Render::BindlessMeshDrawDesc::MaterialType::Unlit;
                particleDraw.alphaType = Render::BindlessMeshDrawDesc::AlphaType::Transparent;
                particleDraw.castShadows = false;

                if (hasResolvedMaterial)
                {
                    const u32 albedoTextureIndex = ResolveMaterialTextureIndex(resolvedMaterial, renderer);
                    const u32 emissiveTextureIndex = ResolveEmissiveTextureIndex(resolvedMaterial, renderer);
                    Runtime::MaterialResolver::ApplyMaterialToDraw(
                        resolvedMaterial,
                        albedoTextureIndex,
                        emissiveTextureIndex,
                        particleDraw);
                    particleDraw.baseColor = Vec4(
                        particleDraw.baseColor.x * lifeColor.x,
                        particleDraw.baseColor.y * lifeColor.y,
                        particleDraw.baseColor.z * lifeColor.z,
                        particleDraw.baseColor.w * lifeColor.w);
                }
                else if (renderAsBillboard && hasDefaultSoftParticleTexture)
                {
                    particleDraw.textureIndex = defaultSoftParticleTextureIndex;
                }

                renderer.SubmitBindlessMeshDraw(particleDraw);
            }
        });

        for (auto it = s_particleEmitterRuntimeStates.begin(); it != s_particleEmitterRuntimeStates.end();)
        {
            if (activeParticleEmitterKeys.find(it->first) == activeParticleEmitterKeys.end())
            {
                it = s_particleEmitterRuntimeStates.erase(it);
                continue;
            }
            ++it;
        }
    }

    Render::EditorSelectionRenderConfig selectionRenderConfig{};
    selectionRenderConfig.enabled = outlinePassNeeded;
    selectionRenderConfig.outlineColor = m_preferences.selectionColor;
    selectionRenderConfig.outlineThickness = m_preferences.selectionLineThickness;
    selectionRenderConfig.debugView = selectionDebugView;

    if (ctx.registry != nullptr
        && outlinePassNeeded
        && selectionDebugView == Render::EditorSelectionDebugView::None
        && m_selectionSystem.HasSelection())
    {
        u32 selectionRectX = 0;
        u32 selectionRectY = 0;
        u32 selectionRectW = 0;
        u32 selectionRectH = 0;
        const f32 selectionRectPadding = m_preferences.selectionLineThickness + 6.0f;
        if (m_selectionSystem.ComputeSelectedScreenBounds(
                m_camera.GetCamera(),
                static_cast<f32>(renderer.GetViewportWidth()),
                static_cast<f32>(renderer.GetViewportHeight()),
                selectionRectPadding,
                selectionRectX,
                selectionRectY,
                selectionRectW,
                selectionRectH))
        {
            selectionRenderConfig.useSelectionRect = true;
            selectionRenderConfig.selectionRectX = selectionRectX;
            selectionRenderConfig.selectionRectY = selectionRectY;
            selectionRenderConfig.selectionRectWidth = selectionRectW;
            selectionRenderConfig.selectionRectHeight = selectionRectH;
        }
    }

    renderer.SetEditorSelectionRenderConfig(selectionRenderConfig);

    if (m_preferences.selectionVisualMode == SelectionVisualMode::Bounds)
    {
        SubmitBoundsSelectionVisualization(renderer);
    }
    SubmitParticleShapeVisualization(renderer);
    SubmitColliderVisualization(renderer);
    SubmitOrbitCameraDistanceVisualization(renderer);
    SubmitTerrainPreviewVisualization(renderer, dtF);
    SubmitCameraPlaneVisualization(renderer);

    {
        CPU_SCOPED_TIMER("Editor ImGui");

        renderer.ImGuiNewFrame();
        ImGuiIO& uiIo = ImGui::GetIO();
        const bool playMouseCaptured =
            (m_state.mode == EditorMode::Play)
            && (platform.GetWindow().GetMouseCaptureMode() == Platform::Window::MouseCaptureMode::Captured);
        if (playMouseCaptured)
        {
            uiIo.ConfigFlags |= ImGuiConfigFlags_NoMouse;
        }
        else
        {
            uiIo.ConfigFlags &= ~ImGuiConfigFlags_NoMouse;
        }
        ImGuizmo::BeginFrame();

        // ── ImGui docking layout ────────────────────────────────────────────
        BeginDockSpace();
        ProcessShortcuts();

        // ── Editor panels ───────────────────────────────────────────────────
        {
            CPU_SCOPED_TIMER("Editor Panels");
            PanelDrawContext panelCtx{
                m_state,
                ctx.registry,
                ctx,
                m_undoRedo,
                m_assetDatabase,
                m_cachedProjectRootStr.c_str()
            };

            if (ctx.registry != nullptr)
            {
                if (PanelVisible(PanelId::Hierarchy))
                {
                    m_hierarchyPanel.Draw(panelCtx, &PanelVisible(PanelId::Hierarchy));
                    if (m_hierarchyPanel.ConsumeCreatePrefabRequest())
                    {
                        static_cast<void>(CreatePrefabFromSelectedEntity(m_ProjectAssetsRoot / "Prefabs"));
                    }
                }
                if (PanelVisible(PanelId::Inspector))
                {
                    m_inspectorPanel.Draw(panelCtx, &PanelVisible(PanelId::Inspector), &m_materialEditorPanel, &PanelVisible(PanelId::MaterialEditor));
                }

                if (m_state.requestOpenFlowGraph)
                {
                    m_state.requestOpenFlowGraph = false;
                    if (m_state.flowGraphAssetPath[0] != '\0')
                    {
                        static_cast<void>(m_flowGraphPanel.OpenGScriptFile(m_state.flowGraphAssetPath));
                    }
                    PanelVisible(PanelId::FlowGraph) = true;
                }

                if (PanelVisible(PanelId::MaterialEditor))
                {
                    m_materialEditorPanel.Draw(panelCtx, &PanelVisible(PanelId::MaterialEditor));

                    Asset::AssetID savedMaterialAssetId = Asset::AssetID::Invalid();
                    Scene::MaterialComponent savedMaterial = {};
                    while (m_materialEditorPanel.ConsumeSavedMaterialUpdate(savedMaterialAssetId, savedMaterial))
                    {
                        if (savedMaterialAssetId.IsValid())
                        {
                            m_materialResolver.PrimeMaterialAsset(savedMaterialAssetId, savedMaterial);
                        }
                    }
                }
                if (PanelVisible(PanelId::AnimationSystem))
                {
                    if (ImGui::Begin(kAnimationSystemWindowName, &PanelVisible(PanelId::AnimationSystem)))
                    {
                        m_animationGraphPanel.DrawContent(panelCtx);

                        if (ImGui::CollapsingHeader("Blend Tree Details", ImGuiTreeNodeFlags_DefaultOpen))
                        {
                            Scene::AnimatorComponent* standaloneAnimator =
                                m_animationGraphPanel.GetStandaloneAnimatorMutable();
                            if (standaloneAnimator != nullptr)
                            {
                                m_animatorBlendTreePanel.DrawContent(
                                    *standaloneAnimator,
                                    ECS::Entity::Invalid(),
                                    *ctx.registry,
                                    m_assetDatabase);
                            }
                            else
                            {
                                m_animatorBlendTreePanel.DrawContent(panelCtx);
                            }
                        }
                    }
                    ImGui::End();
                }
                if (PanelVisible(PanelId::FlowGraph))
                {
                    m_flowGraphPanel.Draw(panelCtx, &PanelVisible(PanelId::FlowGraph));
                }
                if (PanelVisible(PanelId::Terrain))
                {
                    DrawTerrainPanel();
                }
                if (PanelVisible(PanelId::Foliage))
                {
                    DrawFoliagePanel();
                }
                if (PanelVisible(PanelId::RenderSettings))
                {
                    if (m_renderSettingsPanel.Draw(panelCtx, &PanelVisible(PanelId::RenderSettings)))
                    {
                        SaveEditorSettings();
                    }
                }
                if (PanelVisible(PanelId::PostProcessSettings))
                {
                    if (m_postProcessSettingsPanel.Draw(panelCtx, &PanelVisible(PanelId::PostProcessSettings)))
                    {
                        SaveEditorSettings();
                    }
                }
            }

            if (PanelVisible(PanelId::Viewport))
            {
                m_viewportPanel.Draw(
                    panelCtx,
                    &PanelVisible(PanelId::Viewport),
                    renderer,
                    m_assetManager,
                    m_camera,
                    m_viewportDebugView,
                    m_activeToolbarTool == EditorToolbarTool::Selection,
                    m_selectionSystem,
                    m_preferences,
                    m_gizmoRenderer,
                    activeRenderCameraViewProjection,
                    m_gizmos,
                    m_subMeshProxyStore);

                if (ctx.registry != nullptr)
                {
                    m_gizmoRenderer.Draw(*ctx.registry, activeRenderCameraViewProjection, m_state);
                }
                DrawTerrainBrushHud();
            }
            else
            {
                m_state.viewportHovered = false;
                m_state.viewportMouseOwned = false;
                m_state.viewportFocused = false;
            }

            if (m_activeToolbarTool == EditorToolbarTool::Terrain && !PanelVisible(PanelId::Terrain))
            {
                SetActiveToolbarTool(EditorToolbarTool::Selection);
            }
            else if (m_activeToolbarTool == EditorToolbarTool::Foliage && !PanelVisible(PanelId::Foliage))
            {
                SetActiveToolbarTool(EditorToolbarTool::Selection);
            }

            const bool shouldCapturePlayMouse =
                (m_state.mode == EditorMode::Play)
                && m_state.viewportFocused
                && platform.GetWindow().IsFocused();
            SetPlayModeMouseCapture(shouldCapturePlayMouse);
            m_gameplayWorld.SetMouseLookEnabled(
                (m_state.mode == EditorMode::Play)
                && (platform.GetWindow().GetMouseCaptureMode() == Platform::Window::MouseCaptureMode::Captured));

            DrawOverlay();

            if (PanelVisible(PanelId::Console))
            {
                m_consolePanel.Draw(panelCtx, &PanelVisible(PanelId::Console));
            }

            if (PanelVisible(PanelId::Profiler))
            {
                m_profilerPanel.Draw(panelCtx, &PanelVisible(PanelId::Profiler));
            }

            // ── Asset browser & import settings panels ──────────────────────────
            if (PanelVisible(PanelId::AssetBrowser))
            {
                m_assetBrowserPanel.Draw(panelCtx, &PanelVisible(PanelId::AssetBrowser), m_assetImporter, m_fileWatcher);

                if (m_assetBrowserPanel.ConsumeOpenMaterialEditorRequest())
                {
                    StringView selectedMaterialPath = m_assetBrowserPanel.GetSelectedAssetPath();
                    static_cast<void>(m_materialEditorPanel.OpenMaterialAssetFromPath(
                        selectedMaterialPath.Data(),
                        m_cachedProjectRootStr.c_str()));
                    PanelVisible(PanelId::MaterialEditor) = true;
                }

                if (m_assetBrowserPanel.ConsumeOpenAnimationSystemRequest())
                {
                    StringView selectedAnimatorPath = m_assetBrowserPanel.GetSelectedAssetPath();
                    if (!selectedAnimatorPath.IsEmpty())
                    {
                        if (!m_animationGraphPanel.OpenAnimatorAssetFromPath(
                                selectedAnimatorPath.Data(),
                            m_cachedProjectRootStr.c_str(),
                            m_assetDatabase))
                        {
                            GEN_LOG_WARN(kLogCategory,
                                         "[EditorApp] Failed to open animator source asset: %.*s",
                                         static_cast<int>(selectedAnimatorPath.Length()),
                                         selectedAnimatorPath.Data());
                        }
                    }
                    PanelVisible(PanelId::AnimationSystem) = true;
                }

                if (m_assetBrowserPanel.ConsumeOpenFlowGraphRequest())
                {
                    StringView selectedFlowGraphPath = m_assetBrowserPanel.GetSelectedAssetPath();
                    if (!selectedFlowGraphPath.IsEmpty())
                    {
                        if (m_flowGraphPanel.OpenGScriptFile(selectedFlowGraphPath.Data()) < 0)
                        {
                            GEN_LOG_WARN(kLogCategory,
                                         "[EditorApp] Failed to open flow graph source asset: %.*s",
                                         static_cast<int>(selectedFlowGraphPath.Length()),
                                         selectedFlowGraphPath.Data());
                        }
                    }
                    PanelVisible(PanelId::FlowGraph) = true;
                }

                char sceneToOpen[512] = {};
                if (m_assetBrowserPanel.ConsumeOpenSceneRequest(sceneToOpen, sizeof(sceneToOpen)))
                {
                    std::filesystem::path scenePath(sceneToOpen);
                    if (!scenePath.is_absolute())
                    {
                        scenePath = m_ProjectRoot / scenePath;
                    }

                    std::error_code ec;
                    scenePath = std::filesystem::absolute(scenePath, ec);
                    if (ec)
                    {
                        scenePath = scenePath.lexically_normal();
                    }
                    else
                    {
                        scenePath = scenePath.lexically_normal();
                    }

                    const std::string scenePathString = scenePath.string();
                    static_cast<void>(OpenSceneFromPath(scenePathString.c_str()));
                }

                char prefabDestination[512] = {};
                if (m_assetBrowserPanel.ConsumeCreatePrefabRequest(prefabDestination, sizeof(prefabDestination)))
                {
                    static_cast<void>(CreatePrefabFromSelectedEntity(std::filesystem::path(prefabDestination)));
                }

                char importDestination[512] = {};
                if (m_assetBrowserPanel.ConsumeImportAssetsRequest(importDestination, sizeof(importDestination)))
                {
                    if (ImportAssetsToDirectory(std::filesystem::path(importDestination)))
                    {
                        PanelVisible(PanelId::ImportSettings) = true;
                    }
                }
            }

            // Update import settings when asset browser selection changes.
            {
                StringView selectedAsset = m_assetBrowserPanel.GetSelectedAssetPath();
                if (!selectedAsset.IsEmpty())
                {
                    m_importSettingsPanel.SetAssetPath(selectedAsset);
                }
            }
            if (PanelVisible(PanelId::ImportSettings))
            {
                static_cast<void>(m_importSettingsPanel.Draw(panelCtx, &PanelVisible(PanelId::ImportSettings), m_assetImporter));
            }

            DrawImportOptionsModal();

            // ── Optional preferences panel ──────────────────────────────────────
            if (s_showPreferences)
            {
                if (m_preferences.DrawPanel(&s_showPreferences))
                {
                    m_preferences.ApplyTheme();
                    if (m_ctx->renderer != nullptr)
                    {
                        m_ctx->renderer->SetVSyncEnabled(m_preferences.vsyncEnabled);
                    }
                    SaveEditorSettings();
                }
            }
        }

        ImGui::End(); // close DockSpace window
    }

    // ── Draw scene meshes + ImGui overlay ───────────────────────────────
    renderer.DrawSubmittedFoliageBatches();
    renderer.DrawSubmittedGrassBatches();
    renderer.DrawSubmittedBindlessMeshes();
    renderer.ImGuiRenderPass();
    renderer.EndFrame();

    ++m_frameCount;
}

void EditorApp::SubmitBoundsSelectionVisualization(Render::Renderer& renderer)
{
    if (!m_selectionSystem.HasSelection())
    {
        return;
    }

    const auto& visibleEntityBounds = m_selectionSystem.VisibleEntityBoundsList();
    for (const EditorSelectionSystem::VisibleEntityBounds& visibleEntity : visibleEntityBounds)
    {
        if (!m_selectionSystem.IsEntitySelected(visibleEntity.entity) || !visibleEntity.worldBounds.IsValid())
        {
            continue;
        }

        const Vec3 center = visibleEntity.worldBounds.Center();
        const Vec3 size = visibleEntity.worldBounds.Size();
        if (size.x <= kEpsilon || size.y <= kEpsilon || size.z <= kEpsilon)
        {
            continue;
        }

        renderer.SubmitEditorBoundsDraw(Render::EditorBoundsDrawDesc{
            .transform = Mat4x4::TRS(center, Quat::Identity(), size),
            .color = m_preferences.selectionColor,
        });
    }
}

void EditorApp::SubmitParticleShapeVisualization(Render::Renderer& renderer)
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr || !m_state.HasSelection())
    {
        return;
    }

    ECS::Registry& registry = *m_ctx->registry;
    const ECS::Entity selectedEntity = m_state.selectedEntity;
    if (!registry.IsAlive(selectedEntity))
    {
        return;
    }

    const auto* particle = registry.TryGetComponent<Scene::ParticleSystemComponent>(selectedEntity);
    const auto* tx = registry.TryGetComponent<Scene::TransformComponent>(selectedEntity);
    if (particle == nullptr || tx == nullptr)
    {
        return;
    }

    const Mat4x4 world = tx->parent.IsValid()
        ? tx->worldMatrix
        : Mat4x4::TRS(tx->localPosition, tx->localRotation, tx->localScale);

    const Vec3 visualizerColor(0.20f, 0.95f, 1.0f);
    Render::EditorWireDrawDesc draw{};
    draw.color = visualizerColor;

    switch (particle->shapeType)
    {
        case Scene::ParticleShapeType::Cone:
        {
            const f32 coneRadius = std::max(particle->coneRadius, 0.001f);
            const f32 coneLength = std::max(particle->coneLength, 0.001f);
            draw.primitive = Render::EditorWirePrimitive::Cone;
            draw.transform = Mat4x4(world * Mat4x4::TRS(
                Vec3::Zero(),
                Quat::Identity(),
                Vec3(coneRadius, coneLength, coneRadius)));
            break;
        }
        case Scene::ParticleShapeType::Sphere:
        {
            const f32 radius = std::max(particle->sphereRadius, 0.001f);
            const f32 diameter = radius * 2.0f;
            draw.primitive = Render::EditorWirePrimitive::Sphere;
            draw.transform = Mat4x4(world * Mat4x4::TRS(
                Vec3::Zero(),
                Quat::Identity(),
                Vec3(diameter)));
            break;
        }
        case Scene::ParticleShapeType::Box:
        {
            const Vec3 extents(
                std::max(particle->boxExtents.x, 0.001f),
                std::max(particle->boxExtents.y, 0.001f),
                std::max(particle->boxExtents.z, 0.001f));
            draw.primitive = Render::EditorWirePrimitive::Cube;
            draw.transform = Mat4x4(world * Mat4x4::TRS(
                Vec3::Zero(),
                Quat::Identity(),
                extents * 2.0f));
            break;
        }
        case Scene::ParticleShapeType::Cylinder:
        {
            const f32 radius = std::max(particle->cylinderRadius, 0.001f);
            const f32 height = std::max(particle->cylinderHeight, 0.001f);
            draw.primitive = Render::EditorWirePrimitive::Cylinder;
            draw.transform = Mat4x4(world * Mat4x4::TRS(
                Vec3::Zero(),
                Quat::Identity(),
                Vec3(radius * 2.0f, height, radius * 2.0f)));
            break;
        }
        case Scene::ParticleShapeType::Hemisphere:
        {
            const f32 radius = std::max(particle->hemisphereRadius, 0.001f);
            draw.primitive = Render::EditorWirePrimitive::Hemisphere;
            draw.transform = Mat4x4(world * Mat4x4::TRS(
                Vec3::Zero(),
                Quat::Identity(),
                Vec3(radius)));
            break;
        }
        default:
            return;
    }

    renderer.SubmitEditorWireDraw(draw);
}

void EditorApp::SubmitColliderVisualization(Render::Renderer& renderer)
{
    if (!m_preferences.showColliderOutlines || m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        return;
    }

    ECS::Registry& registry = *m_ctx->registry;
    auto submitCollider = [&](ECS::Entity entity,
                              const Scene::TransformComponent& tx,
                              Physics::ColliderComponent& collider)
    {
        if (m_preferences.colliderOutlinesOnlySelected && !m_selectionSystem.IsEntitySelected(entity))
        {
            return;
        }

        Physics::SyncColliderWorldData(tx, collider);
        if (!collider.worldBounds.IsValid())
        {
            return;
        }

        const Mat4x4 worldTx = tx.parent.IsValid()
            ? tx.worldMatrix
            : Mat4x4::TRS(tx.localPosition, tx.localRotation, tx.localScale);

        const Vec3 worldCenter = worldTx.TransformPoint(collider.centerOffset);
        const f32 worldScaleX = worldTx.TransformDirection(Vec3::Right()).Length();
        const f32 worldScaleY = worldTx.TransformDirection(Vec3::Up()).Length();
        const f32 worldScaleZ = worldTx.TransformDirection(Vec3::Forward()).Length();

        glm::mat3 worldBasis(worldTx.Glm());
        if (worldScaleX > kEpsilon) { worldBasis[0] /= worldScaleX; }
        if (worldScaleY > kEpsilon) { worldBasis[1] /= worldScaleY; }
        if (worldScaleZ > kEpsilon) { worldBasis[2] /= worldScaleZ; }
        const Quat worldRotation = Quat(glm::quat_cast(worldBasis)).Normalized();

        Render::EditorWireDrawDesc draw{};
        draw.color = m_preferences.colliderOutlineColor;

        switch (collider.type)
        {
            case Physics::ColliderType::Sphere:
            {
                const f32 diameter = collider.worldRadius * 2.0f;
                if (diameter <= kEpsilon)
                {
                    return;
                }

                draw.primitive = Render::EditorWirePrimitive::Sphere;
                draw.transform = Mat4x4::TRS(worldCenter, Quat::Identity(), Vec3(diameter));
                break;
            }
            case Physics::ColliderType::Capsule:
            {
                const f32 diameter = collider.worldRadius * 2.0f;
                if (diameter <= kEpsilon || collider.worldHeight <= kEpsilon)
                {
                    return;
                }

                const Vec3 upAxis = worldRotation.GetUp().NormalizedSafe();
                const f32 segmentHalf = std::max(collider.worldHeight * 0.5f - collider.worldRadius, 0.0f);

                if (segmentHalf > kEpsilon)
                {
                    renderer.SubmitEditorWireDraw(Render::EditorWireDrawDesc{
                        .primitive = Render::EditorWirePrimitive::Cylinder,
                        .transform = Mat4x4::TRS(worldCenter,
                                                 worldRotation,
                                                 Vec3(diameter, segmentHalf * 2.0f, diameter)),
                        .color = draw.color,
                    });
                }

                const Vec3 capOffset = upAxis * segmentHalf;
                renderer.SubmitEditorWireDraw(Render::EditorWireDrawDesc{
                    .primitive = Render::EditorWirePrimitive::Sphere,
                    .transform = Mat4x4::TRS(worldCenter + capOffset,
                                             Quat::Identity(),
                                             Vec3(diameter)),
                    .color = draw.color,
                });
                renderer.SubmitEditorWireDraw(Render::EditorWireDrawDesc{
                    .primitive = Render::EditorWirePrimitive::Sphere,
                    .transform = Mat4x4::TRS(worldCenter - capOffset,
                                             Quat::Identity(),
                                             Vec3(diameter)),
                    .color = draw.color,
                });

                // Capsule is submitted as composed primitives above.
                return;
            }
            case Physics::ColliderType::Box:
            {
                const Vec3 sourceHalfExtents = collider.useMeshBounds
                    ? collider.meshBoundsHalfExtents
                    : collider.halfExtents;
                const Vec3 scaledHalfExtents(std::fabs(sourceHalfExtents.x * worldScaleX),
                                             std::fabs(sourceHalfExtents.y * worldScaleY),
                                             std::fabs(sourceHalfExtents.z * worldScaleZ));
                const Vec3 size = scaledHalfExtents * 2.0f;
                if (size.x <= kEpsilon || size.y <= kEpsilon || size.z <= kEpsilon)
                {
                    return;
                }

                draw.primitive = Render::EditorWirePrimitive::Cube;
                draw.transform = Mat4x4::TRS(worldCenter, worldRotation, size);
                break;
            }
            case Physics::ColliderType::Mesh:
            {
                const Vec3 sourceHalfExtents = collider.meshBoundsHalfExtents;
                const Vec3 scaledHalfExtents(std::fabs(sourceHalfExtents.x * worldScaleX),
                                             std::fabs(sourceHalfExtents.y * worldScaleY),
                                             std::fabs(sourceHalfExtents.z * worldScaleZ));
                const Vec3 size = scaledHalfExtents * 2.0f;
                if (size.x <= kEpsilon || size.y <= kEpsilon || size.z <= kEpsilon)
                {
                    return;
                }

                draw.primitive = Render::EditorWirePrimitive::Cube;
                draw.transform = Mat4x4::TRS(worldCenter, worldRotation, size);
                break;
            }
            case Physics::ColliderType::Plane:
            {
                const Vec3 scaledHalfExtents(std::fabs(collider.planeExtents.x * worldScaleX),
                                             std::fabs(collider.planeExtents.y),
                                             std::fabs(collider.planeExtents.z * worldScaleZ));
                const Vec3 size = scaledHalfExtents * 2.0f;
                if (size.x <= kEpsilon || size.y <= kEpsilon || size.z <= kEpsilon)
                {
                    return;
                }

                draw.primitive = Render::EditorWirePrimitive::Cube;
                draw.transform = Mat4x4::TRS(worldCenter, worldRotation, size);
                break;
            }
            default:
            {
                const Vec3 size = collider.worldBounds.Size();
                if (size.x <= kEpsilon || size.y <= kEpsilon || size.z <= kEpsilon)
                {
                    return;
                }

                draw.primitive = Render::EditorWirePrimitive::Cube;
                draw.transform = Mat4x4::TRS(collider.worldBounds.Center(), Quat::Identity(), size);
                break;
            }
        }

        if (draw.transform.GetScale().LengthSquared() <= kEpsilon)
        {
            return;
        }

        renderer.SubmitEditorWireDraw(draw);
    };

    if (m_preferences.colliderOutlinesOnlySelected)
    {
        for (ECS::Entity entity : m_selectionSystem.State().selected)
        {
            if (!entity.IsValid() || !registry.IsAlive(entity))
            {
                continue;
            }

            const Scene::TransformComponent* tx = registry.TryGetComponent<Scene::TransformComponent>(entity);
            Physics::ColliderComponent* collider = registry.TryGetComponent<Physics::ColliderComponent>(entity);
            if (tx == nullptr || collider == nullptr)
            {
                continue;
            }

            submitCollider(entity, *tx, *collider);
        }
        return;
    }

    ECS::Query<ECS::Read<Scene::TransformComponent>, ECS::Write<Physics::ColliderComponent>> colliderQuery(registry);
    colliderQuery.ForEachWithEntity([&](ECS::Entity entity,
                                        const Scene::TransformComponent& tx,
                                        Physics::ColliderComponent& collider)
    {
        submitCollider(entity, tx, collider);
    });
}

void EditorApp::SubmitOrbitCameraDistanceVisualization(Render::Renderer& renderer)
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr || !m_state.HasSelection())
    {
        return;
    }

    ECS::Registry& registry = *m_ctx->registry;
    const ECS::Entity orbitEntity = m_state.selectedEntity;
    if (!registry.IsAlive(orbitEntity))
    {
        return;
    }

    const auto* orbit = registry.TryGetComponent<Gameplay::OrbitCameraComponent>(orbitEntity);
    const auto* orbitTransform = registry.TryGetComponent<Scene::TransformComponent>(orbitEntity);
    if (orbit == nullptr || orbitTransform == nullptr)
    {
        return;
    }

    ECS::Entity childCameraEntity = ECS::Entity::Invalid();
    ECS::Query<ECS::Read<Scene::TransformComponent>, ECS::Read<Scene::CameraComponent>> cameraQuery(registry);
    cameraQuery.ForEachWithEntity([&](ECS::Entity entity,
                                      const Scene::TransformComponent& transform,
                                      const Scene::CameraComponent& camera)
    {
        if (!Scene::IsEntityActiveInHierarchy(entity, registry))
        {
            return;
        }

        if (transform.parent != orbitEntity)
        {
            return;
        }

        if (!childCameraEntity.IsValid())
        {
            childCameraEntity = entity;
            return;
        }

        const auto* existingCamera = registry.TryGetComponent<Scene::CameraComponent>(childCameraEntity);
        if (existingCamera == nullptr || (!existingCamera->isActive && camera.isActive))
        {
            childCameraEntity = entity;
        }
    });

    const Vec3 pivotPosition = orbitTransform->worldMatrix.GetTranslation();

    Vec3 cameraPosition = orbit->currentPosition;
    if (childCameraEntity.IsValid())
    {
        if (const auto* childTransform = registry.TryGetComponent<Scene::TransformComponent>(childCameraEntity);
            childTransform != nullptr)
        {
            cameraPosition = childTransform->worldMatrix.GetTranslation();
        }
    }
    else
    {
        const Quat orbitRotation = Quat::FromEuler(DegToRad(orbit->pitch), DegToRad(orbit->yaw), 0.0f);
        cameraPosition = pivotPosition + orbitRotation.RotateVector(Vec3(0.0f, 0.0f, orbit->distance));
    }

    const Vec3 armVector = cameraPosition - pivotPosition;
    const f32 armLength = armVector.Length();
    if (armLength <= kEpsilon)
    {
        return;
    }

    const Vec3 armDirection = Vec3(armVector / armLength).NormalizedSafe();
    const Vec3 upHint = (std::fabs(armDirection.Dot(Vec3::Up())) > 0.98f)
        ? Vec3::Forward()
        : Vec3::Up();

    Scene::Camera lineCamera{};
    lineCamera.position = Vec3::Zero();
    lineCamera.orientation = Quat::Identity();
    lineCamera.LookAt(armDirection, upHint);

    const f32 lineThickness = std::clamp(armLength * 0.01f, 0.008f, 0.08f);
    const f32 markerSize = std::clamp(lineThickness * 3.0f, 0.03f, 0.15f);
    const Vec3 lineColor(1.0f, 0.45f, 0.15f);
    const Vec3 pivotMarkerColor(0.25f, 0.95f, 0.45f);
    const Vec3 cameraMarkerColor(0.95f, 0.85f, 0.25f);

    renderer.SubmitEditorBoundsDraw(Render::EditorBoundsDrawDesc{
        .transform = Mat4x4::TRS(
            Vec3((pivotPosition + cameraPosition) * 0.5f),
            lineCamera.orientation,
            Vec3(lineThickness, lineThickness, armLength)),
        .color = lineColor,
    });

    renderer.SubmitEditorBoundsDraw(Render::EditorBoundsDrawDesc{
        .transform = Mat4x4::TRS(pivotPosition, Quat::Identity(), Vec3(markerSize)),
        .color = pivotMarkerColor,
    });

    renderer.SubmitEditorBoundsDraw(Render::EditorBoundsDrawDesc{
        .transform = Mat4x4::TRS(cameraPosition, Quat::Identity(), Vec3(markerSize)),
        .color = cameraMarkerColor,
    });
}

void EditorApp::SubmitCameraPlaneVisualization(Render::Renderer& renderer)
{
    if (m_state.mode == EditorMode::Play
        || m_ctx == nullptr
        || m_ctx->registry == nullptr)
    {
        return;
    }

    ECS::Registry& registry = *m_ctx->registry;
    const bool selectedEntityIsCamera =
        m_state.HasSelection()
        && registry.IsAlive(m_state.selectedEntity)
        && registry.TryGetComponent<Scene::CameraComponent>(m_state.selectedEntity) != nullptr;
    if (!m_showCameraPlanes && !selectedEntityIsCamera)
    {
        return;
    }

    const ECS::Entity selectedCameraEntity = selectedEntityIsCamera
        ? m_state.selectedEntity
        : ECS::Entity::Invalid();

    ECS::Query<ECS::Read<Scene::CameraComponent>> cameraQuery(registry);
    cameraQuery.ForEachWithEntity([&](ECS::Entity entity, const Scene::CameraComponent& cameraComponent)
    {
        const bool isSelectedCamera = selectedCameraEntity.IsValid() && entity == selectedCameraEntity;
        if (!m_showCameraPlanes && !isSelectedCamera)
        {
            return;
        }

        Scene::Camera debugCamera = cameraComponent.camera;

        if (const auto* tx = registry.TryGetComponent<Scene::TransformComponent>(entity); tx != nullptr)
        {
            debugCamera.position = tx->worldMatrix.GetTranslation();

            const Vec3 forward = tx->worldMatrix.TransformDirection(Vec3::Forward()).NormalizedSafe();
            const Vec3 up = tx->worldMatrix.TransformDirection(Vec3::Up()).NormalizedSafe();
            if (forward.LengthSquared() > kEpsilon && up.LengthSquared() > kEpsilon)
            {
                debugCamera.LookAt(debugCamera.position + forward, up);
            }
        }

        const f32 nearPlane = std::max(debugCamera.nearPlane, 0.001f);
        const f32 farPlane = std::max(debugCamera.farPlane, nearPlane + 0.01f);
        const f32 aspect = (debugCamera.aspectRatio > kEpsilon)
            ? debugCamera.aspectRatio
            : (16.0f / 9.0f);

        f32 nearHalfHeight = 0.0f;
        f32 nearHalfWidth = 0.0f;
        f32 farHalfHeight = 0.0f;
        f32 farHalfWidth = 0.0f;

        if (debugCamera.projectionMode == Scene::ProjectionMode::Orthographic)
        {
            const f32 halfHeight = std::max(debugCamera.orthoSize, 0.001f);
            const f32 halfWidth = halfHeight * aspect;
            nearHalfHeight = halfHeight;
            nearHalfWidth = halfWidth;
            farHalfHeight = halfHeight;
            farHalfWidth = halfWidth;
        }
        else
        {
            const f32 halfFov = std::clamp(debugCamera.fovY * 0.5f, 0.01f, 1.55f);
            const f32 tanHalfFov = std::tan(halfFov);
            nearHalfHeight = nearPlane * tanHalfFov;
            nearHalfWidth = nearHalfHeight * aspect;
            farHalfHeight = farPlane * tanHalfFov;
            farHalfWidth = farHalfHeight * aspect;
        }

        const Vec3 forward = debugCamera.Forward().NormalizedSafe();
        if (forward.LengthSquared() <= kEpsilon)
        {
            return;
        }

        const Vec3 nearCenter = debugCamera.position + (forward * nearPlane);
        const Vec3 farCenter = debugCamera.position + (forward * farPlane);

        const Vec3 right = debugCamera.Right().NormalizedSafe();
        const Vec3 up = debugCamera.Up().NormalizedSafe();
        if (right.LengthSquared() <= kEpsilon || up.LengthSquared() <= kEpsilon)
        {
            return;
        }

        const Vec3 nearTopLeft = nearCenter + (up * nearHalfHeight) - (right * nearHalfWidth);
        const Vec3 nearTopRight = nearCenter + (up * nearHalfHeight) + (right * nearHalfWidth);
        const Vec3 nearBottomRight = nearCenter - (up * nearHalfHeight) + (right * nearHalfWidth);
        const Vec3 nearBottomLeft = nearCenter - (up * nearHalfHeight) - (right * nearHalfWidth);

        const Vec3 farTopLeft = farCenter + (up * farHalfHeight) - (right * farHalfWidth);
        const Vec3 farTopRight = farCenter + (up * farHalfHeight) + (right * farHalfWidth);
        const Vec3 farBottomRight = farCenter - (up * farHalfHeight) + (right * farHalfWidth);
        const Vec3 farBottomLeft = farCenter - (up * farHalfHeight) - (right * farHalfWidth);

        const f32 nearThickness = std::clamp(nearPlane * 0.05f, 0.005f, 0.10f);
        const f32 farThickness = std::clamp(farPlane * 0.001f, 0.01f, 0.25f);
        const f32 edgeThickness = std::clamp(farPlane * 0.0006f, 0.004f, 0.08f);

        const Vec3 nearColor = isSelectedCamera
            ? Vec3(0.30f, 1.00f, 0.30f)
            : (cameraComponent.isActive
            ? Vec3(0.15f, 0.95f, 1.0f)
            : Vec3(0.25f, 0.60f, 0.75f));
        const Vec3 farColor = isSelectedCamera
            ? Vec3(1.00f, 0.95f, 0.25f)
            : (cameraComponent.isActive
            ? Vec3(1.0f, 0.75f, 0.20f)
            : Vec3(0.65f, 0.45f, 0.20f));
        const Vec3 edgeColor = isSelectedCamera
            ? Vec3(0.80f, 1.00f, 0.45f)
            : (cameraComponent.isActive
            ? Vec3(0.95f, 0.95f, 1.0f)
            : Vec3(0.55f, 0.68f, 0.78f));

        const auto submitFrustumEdge = [&](const Vec3& a, const Vec3& b, const Vec3& color)
        {
            const Vec3 edgeVec = Vec3(b - a);
            const f32 edgeLength = edgeVec.Length();
            if (edgeLength <= kEpsilon)
            {
                return;
            }

            const Vec3 edgeDir = Vec3(edgeVec / edgeLength).NormalizedSafe();
            const Vec3 edgeUpHint = (std::fabs(edgeDir.Dot(Vec3::Up())) > 0.98f)
                ? Vec3::Forward()
                : Vec3::Up();

            Scene::Camera edgeCamera{};
            edgeCamera.position = Vec3::Zero();
            edgeCamera.orientation = Quat::Identity();
            edgeCamera.LookAt(edgeDir, edgeUpHint);

            renderer.SubmitEditorBoundsDraw(Render::EditorBoundsDrawDesc{
                .transform = Mat4x4::TRS(
                    Vec3((a + b) * 0.5f),
                    edgeCamera.orientation,
                    Vec3(edgeThickness, edgeThickness, edgeLength)),
                .color = color,
            });
        };

        renderer.SubmitEditorBoundsDraw(Render::EditorBoundsDrawDesc{
            .transform = Mat4x4::TRS(
                nearCenter,
                debugCamera.orientation,
                Vec3(nearHalfWidth * 2.0f, nearHalfHeight * 2.0f, nearThickness)),
            .color = nearColor,
        });

        renderer.SubmitEditorBoundsDraw(Render::EditorBoundsDrawDesc{
            .transform = Mat4x4::TRS(
                farCenter,
                debugCamera.orientation,
                Vec3(farHalfWidth * 2.0f, farHalfHeight * 2.0f, farThickness)),
            .color = farColor,
        });

        submitFrustumEdge(nearTopLeft, nearTopRight, edgeColor);
        submitFrustumEdge(nearTopRight, nearBottomRight, edgeColor);
        submitFrustumEdge(nearBottomRight, nearBottomLeft, edgeColor);
        submitFrustumEdge(nearBottomLeft, nearTopLeft, edgeColor);

        submitFrustumEdge(farTopLeft, farTopRight, edgeColor);
        submitFrustumEdge(farTopRight, farBottomRight, edgeColor);
        submitFrustumEdge(farBottomRight, farBottomLeft, edgeColor);
        submitFrustumEdge(farBottomLeft, farTopLeft, edgeColor);

        submitFrustumEdge(nearTopLeft, farTopLeft, edgeColor);
        submitFrustumEdge(nearTopRight, farTopRight, edgeColor);
        submitFrustumEdge(nearBottomRight, farBottomRight, edgeColor);
        submitFrustumEdge(nearBottomLeft, farBottomLeft, edgeColor);

        // Selected camera uses a cleaner frustum debug to reduce viewport clutter:
        // keep near/far planes + side connectors, hide only perspective origin rays.
        if (!isSelectedCamera)
        {
            if (debugCamera.projectionMode == Scene::ProjectionMode::Perspective)
            {
                submitFrustumEdge(debugCamera.position, nearTopLeft, edgeColor);
                submitFrustumEdge(debugCamera.position, nearTopRight, edgeColor);
                submitFrustumEdge(debugCamera.position, nearBottomRight, edgeColor);
                submitFrustumEdge(debugCamera.position, nearBottomLeft, edgeColor);
            }
        }
    });
}

void EditorApp::DrawOverlay()
{
    if (!m_preferences.showFps && !m_preferences.showStats)
    {
        return;
    }

    if (m_ctx == nullptr || m_ctx->platform == nullptr)
    {
        return;
    }

    ImVec2 overlayPos = ImVec2(m_state.viewportScreenX + 12.0f, m_state.viewportScreenY + 12.0f);
    if (m_state.viewportWidth <= 0.0f || m_state.viewportHeight <= 0.0f)
    {
        const ImGuiViewport* mainViewport = ImGui::GetMainViewport();
        overlayPos = ImVec2(mainViewport->WorkPos.x + 12.0f, mainViewport->WorkPos.y + 12.0f);
    }

    ImGui::SetNextWindowPos(overlayPos, ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.40f);

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration |
                             ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoDocking |
                             ImGuiWindowFlags_AlwaysAutoResize |
                             ImGuiWindowFlags_NoFocusOnAppearing |
                             ImGuiWindowFlags_NoNav;

    if (ImGui::Begin("EditorOverlay", nullptr, flags))
    {
        const Platform::Timer& timer = m_ctx->platform->GetTimer();

        if (m_preferences.showFps)
        {
            static f32 s_cpuMsSmoothed = 0.0f;
            static f32 s_gpuMsSmoothed = 0.0f;
            static bool s_cpuMsInitialized = false;
            static bool s_gpuMsInitialized = false;

            f32 uncappedFrameMsNow = static_cast<f32>(timer.DeltaTime() * 1000.0);
            f32 uncappedFpsNow = (uncappedFrameMsNow > 0.1f) ? (1000.0f / uncappedFrameMsNow) : 0.0f;

            f32 frameMsNow = uncappedFrameMsNow;
            f32 fpsNow = uncappedFpsNow;

            f32 cpuMsNow = frameMsNow;
            f32 gpuMsNow = 0.0f;
            bool hasGpuFrameTime = false;
            f32 renderSkipPercent = 0.0f;
            bool hasRenderStats = false;
            Render::RendererFrameStats frameStats{};

            if (m_ctx->renderer != nullptr)
            {
                frameStats = m_ctx->renderer->GetFrameStats();
                if (frameStats.presentIntervalAvgMs > kEpsilon)
                {
                    frameMsNow = frameStats.presentIntervalAvgMs;
                    fpsNow = 1000.0f / frameMsNow;
                    hasRenderStats = true;
                }
                else if (frameStats.presentedFps > kEpsilon)
                {
                    fpsNow = frameStats.presentedFps;
                    frameMsNow = 1000.0f / fpsNow;
                    hasRenderStats = true;
                }

                renderSkipPercent = frameStats.skippedBeginFramePercent;
            }

            Runtime::ProfilerManager& profiler = Runtime::ProfilerManager::Get();
            if (profiler.HasFrameData())
            {
                const Runtime::FrameProfileData& frameProfile = profiler.GetLatestFrameData();
                cpuMsNow = std::max(frameProfile.frameTimeMs, 0.0f);
                if (cpuMsNow > 0.1f)
                {
                    uncappedFrameMsNow = cpuMsNow;
                    uncappedFpsNow = 1000.0f / uncappedFrameMsNow;
                }

                for (const Runtime::ProfileSample& sample : frameProfile.gpuSamples)
                {
                    if (sample.name == "Frame")
                    {
                        gpuMsNow = std::max(sample.durationMs, 0.0f);
                        hasGpuFrameTime = true;
                        break;
                    }
                }

                if (!hasGpuFrameTime)
                {
                    f32 maxGpuSampleMs = 0.0f;
                    for (const Runtime::ProfileSample& sample : frameProfile.gpuSamples)
                    {
                        maxGpuSampleMs = std::max(maxGpuSampleMs, sample.durationMs);
                    }

                    if (maxGpuSampleMs > 0.0f)
                    {
                        gpuMsNow = maxGpuSampleMs;
                        hasGpuFrameTime = true;
                    }
                }
            }

            static constexpr f32 kTimingSmoothingAlpha = 0.15f;
            if (!s_cpuMsInitialized)
            {
                s_cpuMsSmoothed = cpuMsNow;
                s_cpuMsInitialized = true;
            }
            else
            {
                s_cpuMsSmoothed += (cpuMsNow - s_cpuMsSmoothed) * kTimingSmoothingAlpha;
            }

            if (hasGpuFrameTime)
            {
                if (!s_gpuMsInitialized)
                {
                    s_gpuMsSmoothed = gpuMsNow;
                    s_gpuMsInitialized = true;
                }
                else
                {
                    s_gpuMsSmoothed += (gpuMsNow - s_gpuMsSmoothed) * kTimingSmoothingAlpha;
                }
            }

            ImGui::Text("FPS: %.1f", fpsNow);
            if (m_preferences.showUncappedFps)
            {
                ImGui::Text("Uncapped FPS: %.1f", uncappedFpsNow);
            }
            ImGui::Text("Frame: %.2f ms", frameMsNow);
            ImGui::Text("CPU Time: %.2f ms", s_cpuMsSmoothed);
            if (s_gpuMsInitialized)
            {
                ImGui::Text("GPU Time: %.2f ms", s_gpuMsSmoothed);
            }
            else
            {
                ImGui::TextDisabled("GPU Time: n/a");
            }

            if (hasRenderStats)
            {
                ImGui::Text("Render Skip: %.1f%%", renderSkipPercent);
            }
        }

        if (m_preferences.showStats)
        {
            u32 entityCount = 0;
            if (m_ctx->registry != nullptr)
            {
                entityCount = CountEntities(*m_ctx->registry);
            }

            u32 drawCallCount = 0;
            u32 batchCount = 0;
            u32 logicalDrawCount = 0;
            u32 sceneItemCount = 0;
            if (m_ctx->renderer != nullptr)
            {
                drawCallCount = m_ctx->renderer->GetLastFrameDrawCallCount();
                batchCount = m_ctx->renderer->GetLastFrameBatchCount();
                logicalDrawCount = m_ctx->renderer->GetLastFrameLogicalDrawCount();
                sceneItemCount = m_ctx->renderer->GetLastFrameSceneItemCount();
            }

            ImGui::Separator();
            ImGui::Text("Entities: %u", entityCount);
            ImGui::Text("Viewport: %.0f x %.0f", m_state.viewportWidth, m_state.viewportHeight);
            ImGui::Text("Main Scene Commands (Last Frame): %u", drawCallCount);
            ImGui::Text("Main Scene Logical Draws: %u", logicalDrawCount);
            ImGui::Text("Submitted Scene Items: %u", sceneItemCount);
            ImGui::Text("Scene Batch Groups: %u", batchCount);

            if (m_state.HasSelection())
            {
                ImGui::Text("Selected: %u (gen %u)",
                            m_state.selectedEntity.index,
                            m_state.selectedEntity.generation);
                if (m_state.HasSubMeshSelection())
                {
                    ImGui::Text("SubMesh: %u", m_state.selectedSubMeshIndex);
                }
            }
            else
            {
                ImGui::Text("Selected: none");
            }
        }
    }
    ImGui::End();
}

// ── DockSpace ───────────────────────────────────────────────────────────────

void EditorApp::BeginDockSpace()
{
    ImGuiWindowFlags windowFlags =
        ImGuiWindowFlags_MenuBar |
        ImGuiWindowFlags_NoDocking |
        ImGuiWindowFlags_NoTitleBar |
        ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoBringToFrontOnFocus |
        ImGuiWindowFlags_NoNavFocus;

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::SetNextWindowViewport(viewport->ID);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::Begin("EditorDockSpace", nullptr, windowFlags);
    ImGui::PopStyleVar(3);

    ImGuiID dockspaceId = ImGui::GetID("EditorDockSpaceID");

    if (ImGui::DockBuilderGetNode(dockspaceId) == nullptr)
    {
        ImGui::DockBuilderRemoveNode(dockspaceId);
        ImGui::DockBuilderAddNode(dockspaceId, ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodeSize(dockspaceId, viewport->WorkSize);

        ImGuiID dockMain = dockspaceId;
        ImGuiID dockLeft   = ImGui::DockBuilderSplitNode(dockMain, ImGuiDir_Left,  0.20f, nullptr, &dockMain);
        ImGuiID dockRight  = ImGui::DockBuilderSplitNode(dockMain, ImGuiDir_Right, 0.25f, nullptr, &dockMain);
        ImGuiID dockBottom = ImGui::DockBuilderSplitNode(dockMain, ImGuiDir_Down,  0.25f, nullptr, &dockMain);

        ImGui::DockBuilderDockWindow(kHierarchyWindowName, dockLeft);
        ImGui::DockBuilderDockWindow(kViewportWindowName,  dockMain);
        ImGui::DockBuilderDockWindow(kInspectorWindowName, dockRight);
        ImGui::DockBuilderDockWindow(kMaterialEditorWindowName, dockRight);
        ImGui::DockBuilderDockWindow(kTerrainWindowName, dockRight);
        ImGui::DockBuilderDockWindow(kFoliageWindowName, dockRight);
        ImGui::DockBuilderDockWindow(kRenderSettingsWindowName, dockRight);
        ImGui::DockBuilderDockWindow(kPostProcessSettingsWindowName, dockRight);
        ImGui::DockBuilderDockWindow(kConsoleWindowName,   dockBottom);
        ImGui::DockBuilderDockWindow(kAssetBrowserWindowName, dockBottom);
        ImGui::DockBuilderDockWindow(kImportSettingsWindowName, dockRight);
        ImGui::DockBuilderDockWindow(kProfilerWindowName, dockBottom);

        ImGui::DockBuilderFinish(dockspaceId);
    }

    DrawMenuBar();
    DrawPlayModeToolbar();

    ImGui::DockSpace(dockspaceId, ImVec2(0.0f, 0.0f),
                     ImGuiDockNodeFlags_PassthruCentralNode);
}

// ── Menu Bar ────────────────────────────────────────────────────────────────

void EditorApp::DrawMenuBar()
{
    if (!ImGui::BeginMenuBar())
    {
        return;
    }

    if (ImGui::BeginMenu("File"))
    {
        if (ImGui::MenuItem("New Scene"))
        {
            CreateNewEmptyScene();
        }
        if (ImGui::MenuItem("Open Scene...", "Ctrl+O"))
        {
            std::vector<std::string> paths;
            if (OpenNativeOpenFileDialog(
                    "Open Scene",
                    "Genesis Scene (*.gscene;*.genscene)|*.gscene;*.genscene|All Files (*.*)|*.*",
                    false,
                    paths) &&
                !paths.empty())
            {
                static_cast<void>(OpenSceneFromPath(paths[0].c_str()));
            }
        }
        if (ImGui::BeginMenu("Open Recent"))
        {
            if (m_recentScenes.empty())
            {
                ImGui::TextDisabled("No recent scenes");
            }
            else
            {
                for (const std::string& recentPath : m_recentScenes)
                {
                    if (ImGui::MenuItem(recentPath.c_str()))
                    {
                        static_cast<void>(OpenSceneFromPath(recentPath.c_str()));
                    }
                }
                ImGui::Separator();
                if (ImGui::MenuItem("Clear Recent"))
                {
                    m_recentScenes.clear();
                    SaveRecentScenes();
                }
            }
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Save Scene"))
        {
            static_cast<void>(SaveCurrentScene());
        }
        if (ImGui::MenuItem("Save Scene As...", "Ctrl+Shift+S"))
        {
            std::string savePath;
            if (OpenNativeSaveFileDialog(
                    "Save Scene As",
                    "Genesis Scene (*.gscene)|*.gscene|All Files (*.*)|*.*",
                    "gscene",
                    savePath))
            {
                static_cast<void>(SaveSceneToPath(savePath.c_str()));
            }
        }
        if (ImGui::MenuItem("Import Assets..."))
        {
            static_cast<void>(ImportAssetsToDirectory(m_ProjectAssetsRoot));
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Quit", "Alt+F4"))
        {
            RequestQuit();
        }
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Edit"))
    {
        if (ImGui::MenuItem("Undo", "Ctrl+Z", false, m_undoRedo.CanUndo()))
        {
            m_undoRedo.Undo();
        }
        if (ImGui::MenuItem("Redo", "Ctrl+Y", false, m_undoRedo.CanRedo()))
        {
            m_undoRedo.Redo();
        }
        if (ImGui::MenuItem(
                "Duplicate",
                "Ctrl+D",
                false,
                m_ctx != nullptr && m_ctx->registry != nullptr && m_state.HasSelection()))
        {
            DuplicateSelectedEntity();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Preferences"))
        {
            s_showPreferences = true;
        }
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Entity"))
    {
        if (ImGui::MenuItem(
                "Create Prefab From Selection",
                nullptr,
                false,
                m_ctx != nullptr && m_ctx->registry != nullptr && m_state.HasSelection()))
        {
            static_cast<void>(CreatePrefabFromSelectedEntity(m_ProjectAssetsRoot / "Prefabs"));
        }
        ImGui::Separator();

        if (ImGui::BeginMenu("Create"))
        {
            if (ImGui::MenuItem("Empty"))
            {
                CreateEmptyEntity();
            }
            ImGui::EndMenu();
        }

        if (ImGui::MenuItem("Camera"))
        {
            CreateCameraEntity();
        }

        if (ImGui::BeginMenu("Primitive Shapes"))
        {
            if (ImGui::MenuItem("Cube"))     { CreatePrimitiveEntity(static_cast<i32>(Scene::MeshGeometryType::Cube)); }
            if (ImGui::MenuItem("Plane"))    { CreatePrimitiveEntity(static_cast<i32>(Scene::MeshGeometryType::Plane)); }
            if (ImGui::MenuItem("Sphere"))   { CreatePrimitiveEntity(static_cast<i32>(Scene::MeshGeometryType::Sphere)); }
            if (ImGui::MenuItem("Cylinder")) { CreatePrimitiveEntity(static_cast<i32>(Scene::MeshGeometryType::Cylinder)); }
            if (ImGui::MenuItem("Cone"))     { CreatePrimitiveEntity(static_cast<i32>(Scene::MeshGeometryType::Cone)); }
            if (ImGui::MenuItem("Capsule"))  { CreatePrimitiveEntity(static_cast<i32>(Scene::MeshGeometryType::Capsule)); }
            if (ImGui::MenuItem("Grid"))     { CreatePrimitiveEntity(static_cast<i32>(Scene::MeshGeometryType::Grid)); }
            ImGui::EndMenu();
        }

        if (ImGui::BeginMenu("Light Types"))
        {
            if (ImGui::MenuItem("Directional Light")) { CreateDirectionalLightEntity(); }
            if (ImGui::MenuItem("Point Light"))       { CreatePointLightEntity(); }
            if (ImGui::MenuItem("Spot Light"))        { CreateSpotLightEntity(); }
            if (ImGui::MenuItem("Skylight"))          { CreateSkylightEntity(); }
            if (ImGui::MenuItem("Skybox"))            { CreateSkyboxEntity(); }
            ImGui::EndMenu();
        }

        if (ImGui::BeginMenu("Effects"))
        {
            if (ImGui::MenuItem("Particle System"))
            {
                CreateParticleSystemEntity();
            }
            ImGui::EndMenu();
        }

        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Play"))
    {
        const bool isPlaying = (m_state.mode == EditorMode::Play);
        const bool isPaused = (m_state.simClockState == SimulationClockState::Paused);
        const bool canStep = isPaused || (m_state.simClockState == SimulationClockState::Stepping);
        if (ImGui::MenuItem(isPlaying ? "Stop" : "Play"))
        {
            if (isPlaying)
            {
                ExitPlayMode();
            }
            else
            {
                EnterPlayMode();
            }
        }

        if (isPlaying)
        {
            if (ImGui::MenuItem(isPaused ? "Resume" : "Pause"))
            {
                if (isPaused)
                {
                    ResumePlayMode();
                }
                else
                {
                    PausePlayMode();
                }
            }

            if (ImGui::MenuItem("Step", nullptr, false, canStep))
            {
                StepPlayMode();
            }
        }
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("View"))
    {
        ImGui::MenuItem(kHierarchyWindowName, nullptr, &PanelVisible(PanelId::Hierarchy));
        ImGui::MenuItem(kInspectorWindowName, nullptr, &PanelVisible(PanelId::Inspector));
        ImGui::MenuItem(kViewportWindowName, nullptr, &PanelVisible(PanelId::Viewport));
        ImGui::MenuItem(kConsoleWindowName, nullptr, &PanelVisible(PanelId::Console));
        ImGui::MenuItem(kAssetBrowserWindowName, nullptr, &PanelVisible(PanelId::AssetBrowser));
        ImGui::MenuItem(kMaterialEditorWindowName, nullptr, &PanelVisible(PanelId::MaterialEditor));
        ImGui::MenuItem(kAnimationSystemWindowName, nullptr, &PanelVisible(PanelId::AnimationSystem));
        if (ImGui::MenuItem(kTerrainWindowName, nullptr, &PanelVisible(PanelId::Terrain))
            && !PanelVisible(PanelId::Terrain)
            && m_activeToolbarTool == EditorToolbarTool::Terrain)
        {
            SetActiveToolbarTool(EditorToolbarTool::Selection);
        }
        if (ImGui::MenuItem(kFoliageWindowName, nullptr, &PanelVisible(PanelId::Foliage))
            && !PanelVisible(PanelId::Foliage)
            && m_activeToolbarTool == EditorToolbarTool::Foliage)
        {
            SetActiveToolbarTool(EditorToolbarTool::Selection);
        }
        ImGui::MenuItem(kRenderSettingsWindowName, nullptr, &PanelVisible(PanelId::RenderSettings));
        ImGui::MenuItem(kPostProcessSettingsWindowName, nullptr, &PanelVisible(PanelId::PostProcessSettings));
        ImGui::MenuItem(kImportSettingsWindowName, nullptr, &PanelVisible(PanelId::ImportSettings));
        ImGui::MenuItem(kProfilerWindowName, nullptr, &PanelVisible(PanelId::Profiler));
        ImGui::MenuItem("Flow Graph", nullptr, &PanelVisible(PanelId::FlowGraph));

        ImGui::Separator();
        if (ImGui::BeginMenu("Debug Views"))
        {
            ImGui::Text("Viewport Buffer Preview");

            Render::Renderer* const renderer = (m_ctx != nullptr) ? m_ctx->renderer : nullptr;

            const auto selectBuffer = [this](Render::EditorViewportDebugView view)
            {
                m_viewportDebugView = view;
            };

            const auto drawDebugBufferItem = [this, renderer, &selectBuffer](const char* label,
                                                       Render::EditorViewportDebugView view)
            {
                const bool selected = (m_viewportDebugView == view);
                const bool available = (renderer != nullptr)
                    && renderer->IsViewportDebugViewAvailable(view);
                if (!available)
                {
                    char unavailableLabel[96]{};
                    std::snprintf(unavailableLabel, sizeof(unavailableLabel), "%s (Unavailable)", label);
                    ImGui::BeginDisabled(true);
                    ImGui::MenuItem(unavailableLabel, nullptr, false, false);
                    ImGui::EndDisabled();
                    return;
                }

                if (ImGui::MenuItem(label, nullptr, selected))
                {
                    selectBuffer(view);
                }
            };

            drawDebugBufferItem("Scene Color", Render::EditorViewportDebugView::SceneColor);
            drawDebugBufferItem("HDR Scene", Render::EditorViewportDebugView::HdrScene);
            drawDebugBufferItem("Wireframe", Render::EditorViewportDebugView::Wireframe);
            drawDebugBufferItem("Edged Faces", Render::EditorViewportDebugView::EdgedFaces);
            drawDebugBufferItem("Depth", Render::EditorViewportDebugView::Depth);
            drawDebugBufferItem("GBuffer: Albedo + AO", Render::EditorViewportDebugView::GBufferAlbedoAo);
            drawDebugBufferItem("GBuffer: Normal", Render::EditorViewportDebugView::GBufferNormal);
            drawDebugBufferItem("GBuffer: Metallic", Render::EditorViewportDebugView::GBufferMetallic);
            drawDebugBufferItem("GBuffer: Roughness", Render::EditorViewportDebugView::GBufferRoughness);
            drawDebugBufferItem("GBuffer: Emissive", Render::EditorViewportDebugView::GBufferEmissive);
            drawDebugBufferItem("SSAO Raw", Render::EditorViewportDebugView::SSAORaw);
            drawDebugBufferItem("SSAO Blur", Render::EditorViewportDebugView::SSAOBlur);
            drawDebugBufferItem("Bloom", Render::EditorViewportDebugView::Bloom);
            drawDebugBufferItem("Bloom Texture", Render::EditorViewportDebugView::BloomTexture);
            drawDebugBufferItem("Selection Edge", Render::EditorViewportDebugView::SelectionEdge);

            ImGui::Separator();
            ImGui::Text("Selection Debug");

            const Render::EditorSelectionDebugView activeSelectionDebug = m_selectionSystem.DebugView();
            bool showIdBuffer = (activeSelectionDebug == Render::EditorSelectionDebugView::IdBuffer);
            bool showMask = (activeSelectionDebug == Render::EditorSelectionDebugView::Mask);

            if (ImGui::MenuItem("Selection ID Buffer", "F9", showIdBuffer))
            {
                m_selectionSystem.ToggleIdBufferDebug();
            }
            if (ImGui::MenuItem("Selection Mask", "F10", showMask))
            {
                m_selectionSystem.ToggleMaskDebug();
            }

            if (ImGui::MenuItem("Camera Planes", nullptr, &m_showCameraPlanes))
            {
                SaveEditorSettings();
            }

            ImGui::EndMenu();
        }
        ImGui::EndMenu();
    }

    ImGui::EndMenuBar();
}

const char* EditorApp::GetToolbarToolLabel(EditorToolbarTool tool)
{
    switch (tool)
    {
        case EditorToolbarTool::Selection:
            return "Selection Tool";
        case EditorToolbarTool::Terrain:
            return "Terrain Tool";
        case EditorToolbarTool::Foliage:
            return "Foliage Tool";
        default:
            return "Selection Tool";
    }
}

void EditorApp::SetActiveToolbarTool(EditorToolbarTool tool)
{
    if (tool != EditorToolbarTool::Terrain)
    {
        CancelTerrainBrushStroke();
    }

    m_activeToolbarTool = tool;

    switch (tool)
    {
        case EditorToolbarTool::Selection:
            PanelVisible(PanelId::Terrain) = false;
            PanelVisible(PanelId::Foliage) = false;
            break;
        case EditorToolbarTool::Terrain:
            PanelVisible(PanelId::Terrain) = true;
            PanelVisible(PanelId::Foliage) = false;
            break;
        case EditorToolbarTool::Foliage:
            PanelVisible(PanelId::Terrain) = false;
            PanelVisible(PanelId::Foliage) = true;
            break;
        default:
            break;
    }
}

void EditorApp::DrawPlayModeToolbar()
{
    const bool isPlaying = (m_state.mode == EditorMode::Play);
    const bool isPaused = (m_state.simClockState == SimulationClockState::Paused);
    const bool canStep = isPlaying
        && (isPaused || m_state.simClockState == SimulationClockState::Stepping);

    const char* saveLabel = ICON_FA_FILE_LINES "##SaveSceneToolbarButton";
    const char* playLabel = isPlaying ? ICON_FA_STOP : ICON_FA_PLAY;
    const char* pauseLabel = isPaused ? ICON_FA_PLAY : ICON_FA_PAUSE;
    const char* stepLabel = ICON_FA_FORWARD_STEP;

    const ImGuiStyle& style = ImGui::GetStyle();
    const float compactButtonHeight = std::max(16.0f, ImGui::GetTextLineHeight() + 3.0f);
    const float framePaddingWidth = style.FramePadding.x * 2.0f;
    const float spacing = style.ItemSpacing.x;
    const ImVec2 compactFramePadding(style.FramePadding.x, std::max(0.0f, style.FramePadding.y - 3.0f));
    const float toolbarStartX = ImGui::GetCursorPosX();
    const float toolbarStartY = ImGui::GetCursorPosY();
    const float leftControlsInset = 26.0f;
    const float leftControlsStartX = toolbarStartX + leftControlsInset;
    const float toolIconSize = std::max(12.0f, compactButtonHeight - 6.0f);
    const float toolIconPadding = 6.0f;
    const float chevronWidth = ImGui::CalcTextSize(ICON_FA_CHEVRON_DOWN).x;

    const auto getToolIconTextureId = [this](EditorToolbarTool tool) -> void*
    {
        if (!m_toolbarIconManager.IsInitialized())
        {
            return nullptr;
        }

        switch (tool)
        {
            case EditorToolbarTool::Selection:
                return m_toolbarIconManager.GetIconTextureId(EditorIconKind::ToolbarSelection);
            case EditorToolbarTool::Terrain:
                return m_toolbarIconManager.GetIconTextureId(EditorIconKind::ToolbarTerrain);
            case EditorToolbarTool::Foliage:
                return m_toolbarIconManager.GetIconTextureId(EditorIconKind::ToolbarFoliage);
            default:
                return nullptr;
        }
    };

    const float saveButtonWidth = ImGui::CalcTextSize(ICON_FA_FILE_LINES).x + framePaddingWidth + 10.0f;
    const float playButtonWidth = ImGui::CalcTextSize(playLabel).x + framePaddingWidth + 14.0f;
    const float pauseButtonWidth = ImGui::CalcTextSize(pauseLabel).x + framePaddingWidth + 14.0f;
    const float stepButtonWidth = ImGui::CalcTextSize(stepLabel).x + framePaddingWidth + 14.0f;
    const float toolButtonWidth = std::max(
        {
            ImGui::CalcTextSize(GetToolbarToolLabel(EditorToolbarTool::Selection)).x,
            ImGui::CalcTextSize(GetToolbarToolLabel(EditorToolbarTool::Terrain)).x,
            ImGui::CalcTextSize(GetToolbarToolLabel(EditorToolbarTool::Foliage)).x,
        })
        + framePaddingWidth
        + toolIconSize
        + toolIconPadding
        + chevronWidth
        + 20.0f;
    const float controlsWidth = playButtonWidth + pauseButtonWidth + stepButtonWidth + (spacing * 2.0f);

    const float horizontalSpace = ImGui::GetContentRegionAvail().x;
    const float centeredControlsX = toolbarStartX + std::max(0.0f, (horizontalSpace - controlsWidth) * 0.5f);

    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, compactFramePadding);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(style.ItemSpacing.x, 0.0f));

    ImGui::SetCursorPos(ImVec2(leftControlsStartX, toolbarStartY));
    if (ImGui::Button(saveLabel, ImVec2(saveButtonWidth, compactButtonHeight)))
    {
        static_cast<void>(SaveCurrentScene());
    }
    if (ImGui::IsItemHovered())
    {
        ImGui::SetTooltip("Save Scene");
    }

    ImGui::SameLine(0.0f, spacing);
    const void* activeToolIconTexture = getToolIconTextureId(m_activeToolbarTool);
    const ImVec2 toolButtonSize(toolButtonWidth, compactButtonHeight);
    if (ImGui::Button("##EditorToolbarToolButton", toolButtonSize))
    {
        ImGui::OpenPopup("##EditorToolbarToolPopup");
    }

    const ImVec2 toolButtonMin = ImGui::GetItemRectMin();
    const ImVec2 toolButtonMax = ImGui::GetItemRectMax();
    ImDrawList* const drawList = ImGui::GetWindowDrawList();
    float toolTextStartX = toolButtonMin.x + style.FramePadding.x;
    if (activeToolIconTexture != nullptr)
    {
        const ImVec2 iconMin(
            toolButtonMin.x + style.FramePadding.x,
            toolButtonMin.y + ((compactButtonHeight - toolIconSize) * 0.5f));
        const ImVec2 iconMax(iconMin.x + toolIconSize, iconMin.y + toolIconSize);
        drawList->AddImage(
            reinterpret_cast<ImTextureID>(const_cast<void*>(activeToolIconTexture)),
            iconMin,
            iconMax,
            ImVec2(0.0f, 0.0f),
            ImVec2(1.0f, 1.0f),
            IM_COL32_WHITE);
        toolTextStartX = iconMax.x + toolIconPadding;
    }

    const char* activeToolLabel = GetToolbarToolLabel(m_activeToolbarTool);
    const ImVec2 activeToolTextSize = ImGui::CalcTextSize(activeToolLabel);
    const float chevronStartX = toolButtonMax.x - style.FramePadding.x - chevronWidth;
    const ImVec2 toolTextPos(
        toolTextStartX,
        toolButtonMin.y + ((compactButtonHeight - activeToolTextSize.y) * 0.5f));
    const ImVec2 chevronPos(
        chevronStartX,
        toolButtonMin.y + ((compactButtonHeight - ImGui::GetTextLineHeight()) * 0.5f));
    drawList->AddText(toolTextPos, ImGui::GetColorU32(ImGuiCol_Text), activeToolLabel);
    drawList->AddText(chevronPos, ImGui::GetColorU32(ImGuiCol_Text), ICON_FA_CHEVRON_DOWN);

    ImGui::SetNextWindowSize(ImVec2(toolButtonWidth + style.WindowPadding.x * 2.0f, 0.0f));
    if (ImGui::BeginPopup("##EditorToolbarToolPopup"))
    {
        ImDrawList* const popupDrawList = ImGui::GetWindowDrawList();
        constexpr EditorToolbarTool toolbarTools[] = {
            EditorToolbarTool::Selection,
            EditorToolbarTool::Terrain,
            EditorToolbarTool::Foliage,
        };
        const float popupItemHeight = compactButtonHeight + 4.0f;

        for (EditorToolbarTool tool : toolbarTools)
        {
            const bool selected = (m_activeToolbarTool == tool);
            void* const iconTexture = getToolIconTextureId(tool);

            ImGui::PushID(static_cast<int>(tool));
            if (ImGui::Selectable("##ToolbarToolItem", selected, 0, ImVec2(toolButtonWidth, popupItemHeight)))
            {
                SetActiveToolbarTool(tool);
                ImGui::CloseCurrentPopup();
            }

            if (selected)
            {
                ImGui::SetItemDefaultFocus();
            }

            const ImVec2 itemMin = ImGui::GetItemRectMin();
            const ImVec2 itemMax = ImGui::GetItemRectMax();
            float itemTextStartX = itemMin.x + style.FramePadding.x;
            if (iconTexture != nullptr)
            {
                const ImVec2 iconMin(
                    itemMin.x + style.FramePadding.x,
                    itemMin.y + ((popupItemHeight - toolIconSize) * 0.5f));
                const ImVec2 iconMax(iconMin.x + toolIconSize, iconMin.y + toolIconSize);
                popupDrawList->AddImage(
                    reinterpret_cast<ImTextureID>(iconTexture),
                    iconMin,
                    iconMax,
                    ImVec2(0.0f, 0.0f),
                    ImVec2(1.0f, 1.0f),
                    IM_COL32_WHITE);
                itemTextStartX = iconMax.x + toolIconPadding;
            }

            const char* itemLabel = GetToolbarToolLabel(tool);
            const ImVec2 itemTextSize = ImGui::CalcTextSize(itemLabel);
            const ImVec2 itemTextPos(
                itemTextStartX,
                itemMin.y + ((itemMax.y - itemMin.y - itemTextSize.y) * 0.5f));
            popupDrawList->AddText(itemTextPos, ImGui::GetColorU32(ImGuiCol_Text), itemLabel);
            ImGui::PopID();
        }

        ImGui::EndPopup();
    }

    const float toolButtonRightX = toolButtonMax.x - ImGui::GetCurrentWindow()->Pos.x;
    const float leftControlsRightX = std::max(leftControlsStartX + saveButtonWidth + spacing + toolButtonWidth, toolButtonRightX);
    const float maxControlsX = toolbarStartX + std::max(0.0f, horizontalSpace - controlsWidth);
    const float minControlsX = leftControlsRightX + spacing * 2.0f;
    float controlsX = centeredControlsX;
    if (minControlsX <= maxControlsX)
    {
        controlsX = std::clamp(centeredControlsX, minControlsX, maxControlsX);
    }
    else
    {
        controlsX = maxControlsX;
    }

    ImGui::SetCursorPos(ImVec2(controlsX, toolbarStartY));

    if (ImGui::Button(playLabel, ImVec2(playButtonWidth, compactButtonHeight)))
    {
        if (isPlaying)
        {
            ExitPlayMode();
        }
        else
        {
            EnterPlayMode();
        }
    }
    if (ImGui::IsItemHovered())
    {
        ImGui::SetTooltip("%s", isPlaying ? "Stop" : "Play");
    }

    ImGui::SameLine(0.0f, spacing);
    ImGui::BeginDisabled(!isPlaying);
    if (ImGui::Button(pauseLabel, ImVec2(pauseButtonWidth, compactButtonHeight)))
    {
        if (isPaused)
        {
            ResumePlayMode();
        }
        else
        {
            PausePlayMode();
        }
    }
    if (ImGui::IsItemHovered())
    {
        ImGui::SetTooltip("%s", isPaused ? "Resume" : "Pause");
    }
    ImGui::EndDisabled();

    ImGui::SameLine(0.0f, spacing);
    ImGui::BeginDisabled(!canStep);
    if (ImGui::Button(stepLabel, ImVec2(stepButtonWidth, compactButtonHeight)))
    {
        StepPlayMode();
    }
    if (ImGui::IsItemHovered())
    {
        ImGui::SetTooltip("Step");
    }
    ImGui::EndDisabled();
    ImGui::PopStyleVar(2);

    ImGui::SetCursorPos(ImVec2(toolbarStartX, toolbarStartY + compactButtonHeight - 1.0f));
    ImGui::Separator();
}

// ── Shortcuts ───────────────────────────────────────────────────────────────

void EditorApp::ProcessShortcuts()
{
    if (m_ctx == nullptr)
    {
        return;
    }

    const Platform::Input& input = m_ctx->GetInput();

    // In play mode, Esc always exits back to edit mode even if text widgets are focused.
    if (m_state.mode == EditorMode::Play && input.IsPhysicalKeyPressed(Platform::Key::Escape))
    {
        ExitPlayMode();
        return;
    }

    if (m_terrainBrushStrokeState.active && input.IsPhysicalKeyPressed(Platform::Key::Escape))
    {
        CancelTerrainBrushStroke();
        return;
    }

    const ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput)
    {
        return;
    }

    // Defer to the graph panels when they own the canvas focus.
    if (m_flowGraphPanel.IsGraphCanvasFocused() || m_animationGraphPanel.IsGraphCanvasFocused())
    {
        return;
    }

    const bool ctrl  = input.IsPhysicalKeyDown(Platform::Key::LeftControl) ||
                       input.IsPhysicalKeyDown(Platform::Key::RightControl) ||
                       input.IsPhysicalKeyDown(Platform::Key::LeftSuper) ||
                       input.IsPhysicalKeyDown(Platform::Key::RightSuper);
    const bool shift = input.IsPhysicalKeyDown(Platform::Key::LeftShift) ||
                       input.IsPhysicalKeyDown(Platform::Key::RightShift);

    // Ctrl+Z: Undo (layout-aware letter).
    if (ctrl && input.IsLayoutLetterPressed('z'))
    {
        if (shift)
        {
            m_undoRedo.Redo();
        }
        else
        {
            m_undoRedo.Undo();
        }
    }

    // Ctrl+Y: Redo (layout-aware letter).
    if (ctrl && input.IsLayoutLetterPressed('y'))
    {
        m_undoRedo.Redo();
    }

    // Ctrl+D: Duplicate selected entity (layout-aware letter).
    if (ctrl && input.IsLayoutLetterPressed('d'))
    {
        DuplicateSelectedEntity();
    }

    // Delete: remove selected entity.
    if (!ctrl && input.IsPhysicalKeyPressed(Platform::Key::Delete) && m_ctx->registry != nullptr)
    {
        if (m_state.HasSelection() && m_ctx->registry->IsAlive(m_state.selectedEntity))
        {
            auto* cmd = new DeleteEntityCommand();
            cmd->registry = m_ctx->registry;
            cmd->entity = m_state.selectedEntity;
            m_undoRedo.Execute(cmd);
            m_state.ClearSelection();
        }
    }

    // Ctrl+O: Open scene (layout-aware letter).
    if (ctrl && input.IsLayoutLetterPressed('o'))
    {
        std::vector<std::string> paths;
        if (OpenNativeOpenFileDialog(
                "Open Scene",
                "Genesis Scene (*.gscene;*.genscene)|*.gscene;*.genscene|All Files (*.*)|*.*",
                false,
                paths) &&
            !paths.empty())
        {
            static_cast<void>(OpenSceneFromPath(paths[0].c_str()));
        }
    }

    // Ctrl+Shift+S: Save Scene As (layout-aware letter).
    if (ctrl && shift && input.IsLayoutLetterPressed('s'))
    {
        std::string savePath;
        if (OpenNativeSaveFileDialog(
                "Save Scene As",
                "Genesis Scene (*.gscene)|*.gscene|All Files (*.*)|*.*",
                "gscene",
                savePath))
        {
            static_cast<void>(SaveSceneToPath(savePath.c_str()));
        }
    }

    // Gizmo shortcuts (only when viewport is focused and not in text input).
    if (m_state.viewportFocused && !io.WantTextInput)
    {
        if (input.IsLayoutLetterPressed('w'))
        {
            m_state.gizmoOp = GizmoOperation::Translate;
        }
        if (input.IsLayoutLetterPressed('e'))
        {
            m_state.gizmoOp = GizmoOperation::Rotate;
        }
        if (input.IsLayoutLetterPressed('r'))
        {
            m_state.gizmoOp = GizmoOperation::Scale;
        }

        // F: Focus on selected entity.
        if (input.IsLayoutLetterPressed('f') && m_state.HasSelection())
        {
            if (m_ctx->registry != nullptr)
            {
                AABB worldBounds{};
                if (ComputeEntityWorldBoundsForFocus(
                        m_state.selectedEntity,
                        *m_ctx->registry,
                        m_assetDatabase,
                        worldBounds)
                    && worldBounds.IsValid())
                {
                    Vec3 focusPoint = worldBounds.Center();
                    f32 focusDistance = 5.0f;
                    f32 focusYaw = m_camera.GetYaw();
                    f32 focusPitch = m_camera.GetPitch();
                    ComputeFocusViewFromBounds(worldBounds,
                                               m_camera.GetCamera(),
                                               focusYaw,
                                               focusPitch,
                                               focusPoint,
                                               focusDistance,
                                               focusYaw,
                                               focusPitch);
                    m_camera.FocusOn(focusPoint, focusDistance, focusYaw, focusPitch);
                }
            }
        }

        if (input.IsPhysicalKeyPressed(Platform::Key::F9))
        {
            m_selectionSystem.ToggleIdBufferDebug();
        }

        if (input.IsPhysicalKeyPressed(Platform::Key::F10))
        {
            m_selectionSystem.ToggleMaskDebug();
        }

        if (input.IsPhysicalKeyPressed(Platform::Key::F11))
        {
            m_selectionSystem.ToggleProjectedAabbs();
        }
    }
}

void EditorApp::CreateNewEmptyScene()
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr || m_ctx->systemAllocator == nullptr)
    {
        return;
    }

    if (m_state.mode == EditorMode::Play)
    {
        ExitPlayMode();
    }

    ClearRegistryEntities(*m_ctx->registry, m_ctx->systemAllocator);
    m_state.ClearSelection();
    m_selectionSystem.Clear();
    m_subMeshProxyStore.Clear();
    m_undoRedo.Clear();
    m_currentScenePath.clear();
    m_hasSnapshot = false;

    EnsureSceneSettingsEntities(*m_ctx->registry);

    if (m_hasDefaultSceneCameraState)
    {
        ApplyEditorCameraState(m_defaultSceneCameraState);
    }

    GEN_LOG_INFO(kLogCategory, "[EditorApp] Created new empty scene");
}

bool EditorApp::OpenSceneFromPath(const char* scenePath)
{
    if (scenePath == nullptr || scenePath[0] == '\0' ||
        m_ctx == nullptr || m_ctx->registry == nullptr || m_ctx->systemAllocator == nullptr)
    {
        return false;
    }

    Scene::World loadWorld(m_ctx->systemAllocator, "EditorOpenWorld");
    Scene::SceneSerializer serializer(m_ctx->systemAllocator);
    auto loadResult = serializer.LoadWorld(loadWorld, StringView(scenePath));
    if (loadResult.IsError())
    {
        GEN_LOG_ERROR(
            kLogCategory,
            "[EditorApp] Failed to open scene: %s (error=%u)",
            scenePath,
            static_cast<u32>(loadResult.Error()));
        return false;
    }

    if (m_state.mode == EditorMode::Play)
    {
        ExitPlayMode();
    }

    ECS::Registry& dst = *m_ctx->registry;
    ECS::Registry& src = loadWorld.GetRegistry();

    ClearRegistryEntities(dst, m_ctx->systemAllocator);
    CopyRegistryToRegistry(src, dst, m_ctx->systemAllocator);
    if (!FinalizeLoadedSceneRegistry(dst,
                                     m_assetDatabase,
                                     m_ctx->assetRegistry,
                                     m_ctx->assetLoader,
                                     m_cachedProjectRootStr.c_str(),
                                     true))
    {
        GEN_LOG_WARN(kLogCategory,
                     "[EditorApp] Scene opened, but one or more linked animator controllers failed to hydrate.");
    }

    m_state.ClearSelection();
    m_selectionSystem.Clear();
    m_subMeshProxyStore.Clear();
    m_undoRedo.Clear();
    m_hasSnapshot = false;

    m_currentScenePath = scenePath;
    NormalizeSlashes(m_currentScenePath);
    AddRecentScene(m_currentScenePath.c_str());

    if (!LoadSceneCameraStateFromPath(m_currentScenePath.c_str()))
    {
        GEN_LOG_INFO(kLogCategory,
                     "[EditorApp] No saved editor camera state for scene: %s",
                     m_currentScenePath.c_str());
    }

    GEN_LOG_INFO(kLogCategory, "[EditorApp] Opened scene: %s", m_currentScenePath.c_str());
    return true;
}

bool EditorApp::IsProtectedDefaultScenePath(const char* scenePath) const
{
    if (scenePath == nullptr || scenePath[0] == '\0')
    {
        return false;
    }

    std::error_code ec;
    const std::filesystem::path inputPath = std::filesystem::absolute(scenePath, ec);
    if (ec)
    {
        return false;
    }

    const std::filesystem::path defaultPath = std::filesystem::absolute(m_ProjectRoot / "default.gscene", ec);
    if (ec)
    {
        return false;
    }

    std::string inputNorm = inputPath.lexically_normal().string();
    std::string defaultNorm = defaultPath.lexically_normal().string();
    NormalizeSlashes(inputNorm);
    NormalizeSlashes(defaultNorm);
    std::transform(inputNorm.begin(), inputNorm.end(), inputNorm.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    std::transform(defaultNorm.begin(), defaultNorm.end(), defaultNorm.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return inputNorm == defaultNorm;
}

bool EditorApp::SaveSceneToPath(const char* scenePath)
{
    if (scenePath == nullptr || scenePath[0] == '\0' ||
        m_ctx == nullptr || m_ctx->registry == nullptr || m_ctx->systemAllocator == nullptr)
    {
        return false;
    }

    if (IsProtectedDefaultScenePath(scenePath))
    {
        GEN_LOG_WARN(kLogCategory,
                     "[EditorApp] Refusing to overwrite protected default scene: %s",
                     scenePath);
        return false;
    }

    Scene::World tempWorld(m_ctx->systemAllocator, "EditorSaveWorld");
    ECS::Registry& src = *m_ctx->registry;
    ECS::Registry& dst = tempWorld.GetRegistry();
    CopyRegistryToRegistry(src, dst, m_ctx->systemAllocator);

    if (!HydrateLinkedAnimatorControllers(dst, m_assetDatabase, m_cachedProjectRootStr.c_str()))
    {
        GEN_LOG_WARN(kLogCategory,
                     "[EditorApp] Scene save is proceeding with one or more linked animator controllers unresolved.");
    }

    Scene::SceneSerializer serializer(m_ctx->systemAllocator);
    auto result = serializer.SaveWorld(tempWorld, StringView(scenePath));
    if (result.IsError())
    {
        GEN_LOG_ERROR(kLogCategory, "[EditorApp] Failed to save scene: %s", scenePath);
        return false;
    }

    if (!SaveLinkedAnimatorControllerSources(dst, m_assetDatabase, m_cachedProjectRootStr.c_str()))
    {
        GEN_LOG_WARN(kLogCategory,
                     "[EditorApp] Scene saved, but one or more linked animator source assets failed to save.");
    }

    m_currentScenePath = scenePath;
    NormalizeSlashes(m_currentScenePath);
    AddRecentScene(m_currentScenePath.c_str());

    if (!SaveSceneCameraStateToPath(m_currentScenePath.c_str()))
    {
        GEN_LOG_WARN(kLogCategory,
                     "[EditorApp] Failed to save editor camera state for scene: %s",
                     m_currentScenePath.c_str());
    }

    GEN_LOG_INFO(kLogCategory, "[EditorApp] Saved scene: %s", m_currentScenePath.c_str());
    return true;
}

bool EditorApp::SaveCurrentScene()
{
    if (!m_currentScenePath.empty())
    {
        if (IsProtectedDefaultScenePath(m_currentScenePath.c_str()))
        {
            std::string savePath;
            if (!OpenNativeSaveFileDialog(
                    "Save Scene As",
                    "Genesis Scene (*.gscene)|*.gscene|All Files (*.*)|*.*",
                    "gscene",
                    savePath))
            {
                return false;
            }
            return SaveSceneToPath(savePath.c_str());
        }

        return SaveSceneToPath(m_currentScenePath.c_str());
    }

    std::string savePath;
    if (!OpenNativeSaveFileDialog(
            "Save Scene",
            "Genesis Scene (*.gscene)|*.gscene|All Files (*.*)|*.*",
            "gscene",
            savePath))
    {
        return false;
    }

    return SaveSceneToPath(savePath.c_str());
}

bool EditorApp::CreatePrefabFromSelectedEntity(const std::filesystem::path& destinationDirectory)
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr || m_ctx->systemAllocator == nullptr || !m_state.HasSelection())
    {
        return false;
    }

    ECS::Registry& sourceRegistry = *m_ctx->registry;
    if (!sourceRegistry.IsAlive(m_state.selectedEntity))
    {
        return false;
    }

    std::error_code ec;
    std::filesystem::create_directories(destinationDirectory, ec);
    if (ec)
    {
        GEN_LOG_ERROR(kLogCategory,
                      "[EditorApp] Failed to create prefab directory: %s",
                      destinationDirectory.string().c_str());
        return false;
    }

    char selectedName[64] = {};
    BuildEntityDisplayName(m_state.selectedEntity, sourceRegistry, selectedName, sizeof(selectedName));
    const std::filesystem::path prefabPath = BuildUniquePrefabPath(destinationDirectory, selectedName);
    if (prefabPath.empty())
    {
        GEN_LOG_ERROR(kLogCategory,
                      "[EditorApp] Failed to allocate unique prefab name in: %s",
                      destinationDirectory.string().c_str());
        return false;
    }

    Scene::World prefabWorld(m_ctx->systemAllocator, "PrefabSaveWorld");
    CopyEntitySubtreeToRegistry(sourceRegistry, m_state.selectedEntity, prefabWorld.GetRegistry(), m_ctx->systemAllocator);

    if (!HydrateLinkedAnimatorControllers(prefabWorld.GetRegistry(),
                                          m_assetDatabase,
                                          m_cachedProjectRootStr.c_str()))
    {
        GEN_LOG_WARN(kLogCategory,
                     "[EditorApp] Prefab save is proceeding with one or more linked animator controllers unresolved.");
    }

    Scene::SceneSerializer serializer(m_ctx->systemAllocator);
    const std::string prefabPathString = prefabPath.generic_string();
    auto result = serializer.SaveWorld(prefabWorld, StringView(prefabPathString.c_str()));
    if (result.IsError())
    {
        GEN_LOG_ERROR(kLogCategory, "[EditorApp] Failed to save prefab: %s", prefabPathString.c_str());
        return false;
    }

    if (!SaveLinkedAnimatorControllerSources(prefabWorld.GetRegistry(),
                                             m_assetDatabase,
                                             m_cachedProjectRootStr.c_str()))
    {
        GEN_LOG_WARN(kLogCategory,
                     "[EditorApp] Prefab saved, but one or more linked animator source assets failed to save.");
    }

    m_assetBrowserPanel.Refresh();
    GEN_LOG_INFO(kLogCategory, "[EditorApp] Saved prefab: %s", prefabPathString.c_str());
    return true;
}

void EditorApp::DuplicateSelectedEntity()
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr || !m_state.HasSelection())
    {
        return;
    }

    ECS::Entity src = m_state.selectedEntity;
    ECS::Entity duplicated = DuplicateEntity(*m_ctx->registry, src);
    if (!duplicated.IsValid())
    {
        return;
    }

    char sourceName[64] = {};
    BuildEntityDisplayName(src, *m_ctx->registry, sourceName, sizeof(sourceName));

    char baseName[64] = {};
    std::snprintf(baseName, sizeof(baseName), "%s", sourceName);
    const usize sourceLen = std::strlen(sourceName);
    if (sourceLen > 4)
    {
        const char* open = std::strrchr(sourceName, '(');
        const char* close = std::strrchr(sourceName, ')');
        if (open != nullptr && close != nullptr && close > open && close[1] == '\0' &&
            open > sourceName && *(open - 1) == ' ')
        {
            bool numericSuffix = true;
            for (const char* p = open + 1; p < close; ++p)
            {
                if (*p < '0' || *p > '9')
                {
                    numericSuffix = false;
                    break;
                }
            }

            if (numericSuffix)
            {
                const usize baseLen = static_cast<usize>((open - 1) - sourceName);
                const usize copyLen = (baseLen < sizeof(baseName) - 1) ? baseLen : sizeof(baseName) - 1;
                std::memcpy(baseName, sourceName, copyLen);
                baseName[copyLen] = '\0';
            }
        }
    }

    AssignUniqueEntityName(duplicated, *m_ctx->registry, baseName);

    m_state.selectedEntity = duplicated;
    GEN_LOG_INFO(kLogCategory,
                 "[EditorApp] Duplicated entity %u -> %u",
                 src.index,
                 duplicated.index);
}

void EditorApp::CreateEmptyEntity()
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        return;
    }

    ECS::Entity e = m_ctx->registry->CreateEntity();
    m_ctx->registry->AddComponent<Scene::TransformComponent>(e);
    AssignUniqueEntityName(e, *m_ctx->registry, "Entity");
    m_state.selectedEntity = e;
}

bool EditorApp::IsTerrainEntitySelected() const
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr || !m_state.HasSelection())
    {
        return false;
    }

    const ECS::Registry& registry = *m_ctx->registry;
    return IsTerrainPatchEntity(registry, m_state.selectedEntity);
}

bool EditorApp::IsTerrainCreationStateValid() const
{
    const TerrainCreationState& state = m_terrainCreationState;
    if (state.width <= 0.0f || state.length <= 0.0f)
    {
        return false;
    }

    if (state.heightResolution <= 1 || state.detailResolution <= 0)
    {
        return false;
    }

    switch (state.terrainType)
    {
        case Scene::TerrainType::Static:
            return state.maxHeight > 0.0f && state.lodDistance > 0.0f;
        case Scene::TerrainType::Infinite:
            return state.chunkSize > 0.0f && state.viewDistance > 0.0f && state.lodLevels > 0;
        case Scene::TerrainType::Voxel:
            return state.voxelSize > 0.0f && state.chunkResolution > 0;
        case Scene::TerrainType::VoxelInfinite:
            return state.voxelSize > 0.0f
                && state.chunkResolution > 0
                && state.viewDistance > 0.0f
                && state.streamingRadius > 0.0f;
        default:
            return false;
    }
}

bool EditorApp::IsTerrainImportStateValid() const
{
    const TerrainCreationState& state = m_terrainCreationState;
    return IsSupportedHeightmapExtension(state.heightmapPath)
        && state.width > 0.0f
        && state.length > 0.0f
        && state.maxHeight > 0.0f
        && state.heightResolution > 1
        && state.detailResolution > 0
        && state.chunkResolution > 1;
}

void EditorApp::DrawTerrainPanel()
{
    if (!ImGui::Begin(kTerrainWindowName, &PanelVisible(PanelId::Terrain)))
    {
        ImGui::End();
        return;
    }

    if (IsTerrainEntitySelected())
    {
        DrawSelectedTerrainUI(m_state.selectedEntity);
        ImGui::End();
        return;
    }

    m_lastTerrainEditorEntity = ECS::Entity::Invalid();

    const char* terrainModeTabs[] = { "Create New", "Import Data" };
    int terrainModeIndex = (m_terrainCreationState.mode == TerrainCreationState::Mode::ImportData) ? 1 : 0;
    if (DrawPanelSegmentedTabs("TerrainCreationModeTabs", terrainModeTabs, 2, &terrainModeIndex))
    {
        m_terrainCreationState.mode = (terrainModeIndex == 1)
            ? TerrainCreationState::Mode::ImportData
            : TerrainCreationState::Mode::CreateNew;
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    if (m_terrainCreationState.mode == TerrainCreationState::Mode::CreateNew)
    {
        DrawCreateNewTerrainUI();
    }
    else
    {
        DrawImportTerrainUI();
    }

    ImGui::End();
}

void EditorApp::DrawFoliagePanel()
{
    if (!ImGui::Begin(kFoliageWindowName, &PanelVisible(PanelId::Foliage)))
    {
        ImGui::End();
        return;
    }

    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        ImGui::TextDisabled("Foliage editor is unavailable without an active registry.");
        ImGui::End();
        return;
    }

    ECS::Registry& registry = *m_ctx->registry;
    const ECS::Entity foliageTerrainEntity = ResolveFoliageTerrainEntity(
        registry,
        m_state.selectedEntity,
        m_lastTerrainEditorEntity);
    if (!foliageTerrainEntity.IsValid())
    {
        ImGui::TextDisabled("No foliage owner available.");
        ImGui::TextDisabled("Select a mesh or terrain patch once, then paint foliage on terrain or static meshes.");
        ImGui::End();
        return;
    }

    m_lastTerrainEditorEntity = foliageTerrainEntity;

    if (foliageTerrainEntity != m_state.selectedEntity)
    {
        if (const auto* terrainName = registry.TryGetComponent<Scene::NameComponent>(foliageTerrainEntity))
        {
            ImGui::Text("Foliage Data Owner: %s", terrainName->name);
        }
        else
        {
            ImGui::Text("Foliage Data Owner: (unnamed entity)");
        }
    }

    Scene::TerrainComponent* terrain = TryGetFoliageOwnerComponent(
        registry,
        foliageTerrainEntity);
    if (terrain == nullptr)
    {
        const bool canCreateFoliageOwner =
            registry.HasComponent<Scene::MeshComponent>(foliageTerrainEntity)
            && registry.HasComponent<Scene::TransformComponent>(foliageTerrainEntity);

        if (!canCreateFoliageOwner)
        {
            ImGui::TextDisabled("Active foliage owner is missing required mesh/transform data.");
            ImGui::End();
            return;
        }

        ImGui::TextDisabled("This mesh does not have foliage data yet.");
        if (ImGui::Button("Enable Foliage On Selected Mesh"))
        {
            bool createdFoliageOwner = false;
            terrain = TryGetOrCreateFoliageOwnerComponent(
                registry,
                foliageTerrainEntity,
                createdFoliageOwner);
            if (createdFoliageOwner)
            {
                m_state.sceneDirty = true;
            }
        }

        if (terrain == nullptr)
        {
            ImGui::End();
            return;
        }
    }

    Scene::TerrainFoliageComponent& foliage = terrain->foliage;
    const int foliageTypeCount = static_cast<int>(foliage.foliageTypes.size());
    if (foliageTypeCount == 0)
    {
        m_foliageEditorState.selectedFoliageType = -1;
    }
    else
    {
        m_foliageEditorState.selectedFoliageType = std::clamp(
            m_foliageEditorState.selectedFoliageType,
            0,
            foliageTypeCount - 1);
    }

    const Scene::FoliageType* selectedFoliageTypePtr =
        (m_foliageEditorState.selectedFoliageType >= 0
            && static_cast<usize>(m_foliageEditorState.selectedFoliageType) < foliage.foliageTypes.size())
        ? &foliage.foliageTypes[static_cast<usize>(m_foliageEditorState.selectedFoliageType)]
        : nullptr;
    const bool selectedTypeIsProceduralGrass = (selectedFoliageTypePtr != nullptr)
        && Scene::IsProceduralGrassRenderType(selectedFoliageTypePtr->renderType);

    bool dataChanged = false;
    bool fullRebuildRequested = false;
    if (selectedTypeIsProceduralGrass
        && BeginInspectorSection({"FoliageProceduralGrassDebug", "Procedural Grass Debug", nullptr, nullptr, true}))
    {
        ImGui::DragInt("Max GPU Grass Candidates/Frame", reinterpret_cast<int*>(&foliage.maxGrassCandidatesPerFrame), 1024.0f, 1024, 4194304);
        ImGui::Checkbox("Force Max Grass Jitter", &m_foliageEditorState.debugForceMaxGrassJitter);
        ImGui::Checkbox("Disable Grass Wind", &m_foliageEditorState.debugDisableGrassWind);
        ImGui::Checkbox("Force Simple Grass Wind", &m_foliageEditorState.debugForceSimpleGrassWind);
        ImGui::Checkbox("Show Grass Render Chunks", &m_foliageEditorState.showGrassRenderChunks);
        EndInspectorSection();
    }
    struct FoliageMeshSlotLayout
    {
        struct Slot
        {
            u32 slotIndex = 0u;
            std::string label{};
        };

        u32 slotCount = 0u;
        bool hasMeshMetadata = false;
        std::vector<Slot> slots{};
    };

    auto resolveFoliageMeshSlotLayout = [&](Asset::AssetID meshAssetId) -> FoliageMeshSlotLayout
    {
        FoliageMeshSlotLayout layout{};
        if (!meshAssetId.IsValid() || m_assetManager == nullptr || m_ctx->assetRegistry == nullptr)
        {
            return layout;
        }

        const auto runtimeHandle = m_assetManager->GetAsset<Asset::GenaRuntimeAssetTag>(meshAssetId);
        const Asset::AssetHandleBase handle = runtimeHandle.ToBase();
        if (!handle.IsValid())
        {
            return layout;
        }

        const u64 meshKey = BuildAssetKey(meshAssetId);
        Asset::GenaMeshView meshView{};
        bool meshValid = false;

        auto cacheIt = s_meshViewCache.find(meshKey);
        if (cacheIt != s_meshViewCache.end())
        {
            meshView = cacheIt->second.mesh;
            meshValid = cacheIt->second.valid;
        }

        if (!meshValid)
        {
            const auto stateResult = m_ctx->assetRegistry->GetState(handle);
            if (stateResult.IsOk() && stateResult.Value() == Asset::AssetLoadState::Loaded)
            {
                const auto dataResult = m_ctx->assetRegistry->GetBinaryData(handle);
                if (dataResult.IsOk())
                {
                    const Span<const u8> data = dataResult.Value();
                    if (data.Data() != nullptr && data.Size() > 0)
                    {
                        CachedMeshView cached{};
                        cached.ownedBytes.assign(data.Data(), data.Data() + data.Size());
                        if (TryParseMeshViewFromOwnedBytes(cached.ownedBytes, cached.mesh, cached.valid))
                        {
                            meshView = cached.mesh;
                            meshValid = true;
                            s_meshViewCache.insert_or_assign(meshKey, std::move(cached));
                        }
                    }
                }
            }
        }

        if (!meshValid || meshView.subMeshCount == 0 || meshView.subMeshData.Data() == nullptr)
        {
            return layout;
        }

        layout.hasMeshMetadata = true;
        u32 maxMaterialIndex = 0u;
        std::unordered_map<u32, std::string> slotLabelByIndex{};
        for (u32 subMeshIndex = 0u; subMeshIndex < meshView.subMeshCount; ++subMeshIndex)
        {
            const Asset::GenaMeshSubMesh subMesh = meshView.GetSubMesh(subMeshIndex);
            maxMaterialIndex = std::max(maxMaterialIndex, subMesh.materialIndex);

            auto& slotLabel = slotLabelByIndex[subMesh.materialIndex];
            if (slotLabel.empty())
            {
                char subMeshName[64] = {};
                if (meshView.TryGetSubMeshName(subMeshIndex, subMeshName, sizeof(subMeshName))
                    && subMeshName[0] != '\0')
                {
                    slotLabel = subMeshName;
                }
            }
        }

        layout.slotCount = std::max(maxMaterialIndex + 1u, 1u);
        layout.slots.reserve(slotLabelByIndex.size());
        for (const auto& [slotIndex, slotName] : slotLabelByIndex)
        {
            FoliageMeshSlotLayout::Slot slot{};
            slot.slotIndex = slotIndex;
            if (!slotName.empty())
            {
                slot.label = slotName;
            }
            layout.slots.push_back(std::move(slot));
        }

        std::sort(
            layout.slots.begin(),
            layout.slots.end(),
            [](const FoliageMeshSlotLayout::Slot& lhs, const FoliageMeshSlotLayout::Slot& rhs)
            {
                return lhs.slotIndex < rhs.slotIndex;
            });

        return layout;
    };

    if (BeginInspectorSection({"FoliageToolMode", "Tool Mode", nullptr, nullptr, true}))
    {
        const char* currentLabel = "Paint";
        switch (m_foliageEditorState.toolMode)
        {
            case Scene::FoliagePlacementMode::Paint: currentLabel = "Paint"; break;
            case Scene::FoliagePlacementMode::Erase: currentLabel = "Erase"; break;
            case Scene::FoliagePlacementMode::Single: currentLabel = "Single"; break;
            default: break;
        }

        if (ImGui::BeginCombo("Mode", currentLabel))
        {
            const Scene::FoliagePlacementMode modes[] = {
                Scene::FoliagePlacementMode::Paint,
                Scene::FoliagePlacementMode::Erase,
                Scene::FoliagePlacementMode::Single,
            };

            for (Scene::FoliagePlacementMode mode : modes)
            {
                const char* label = "Paint";
                switch (mode)
                {
                    case Scene::FoliagePlacementMode::Paint: label = "Paint"; break;
                    case Scene::FoliagePlacementMode::Erase: label = "Erase"; break;
                    case Scene::FoliagePlacementMode::Single: label = "Single"; break;
                    default: break;
                }

                const bool selected = (m_foliageEditorState.toolMode == mode);
                if (ImGui::Selectable(label, selected))
                {
                    m_foliageEditorState.toolMode = mode;
                }
                if (selected)
                {
                    ImGui::SetItemDefaultFocus();
                }
            }

            ImGui::EndCombo();
        }
        EndInspectorSection();
    }

    if (BeginInspectorSection({"FoliageBrush", "Brush", nullptr, nullptr, true}))
    {
        if (BeginPropertyGrid("FoliageBrushGrid"))
        {
            DrawPropertyDragFloat("Brush Size", &m_foliageEditorState.brushSize, 0.1f, 0.1f, 100000.0f, "%.2f");
            DrawPropertySliderFloat("Brush Strength", &m_foliageEditorState.brushStrength, 0.0f, 1.0f, "%.2f");
            DrawPropertyDragFloat("Brush Density Scale", &m_foliageEditorState.brushDensity, 0.01f, 0.0f, 1000.0f, "%.2f");
            EndPropertyGrid();
        }
        m_foliageEditorState.brushSize = std::max(m_foliageEditorState.brushSize, 0.1f);
        m_foliageEditorState.brushStrength = std::clamp(m_foliageEditorState.brushStrength, 0.0f, 1.0f);
        m_foliageEditorState.brushDensity = std::max(m_foliageEditorState.brushDensity, 0.0f);
        EndInspectorSection();
    }

    if (BeginInspectorSection({"FoliageSelectedType", "Foliage Type", nullptr, nullptr, true}))
    {
        const int selectedIndex = m_foliageEditorState.selectedFoliageType;
        if (selectedIndex < 0 || selectedIndex >= static_cast<int>(foliage.foliageTypes.size()))
        {
            ImGui::TextDisabled("No foliage type selected.");
        }
        else
        {
            Scene::FoliageType& type = foliage.foliageTypes[static_cast<usize>(selectedIndex)];

            char nameBuffer[128] = {};
            std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", type.name.c_str());
            if (ImGui::InputText("Name", nameBuffer, sizeof(nameBuffer)))
            {
                type.name = (nameBuffer[0] != '\0') ? nameBuffer : "Foliage";
                dataChanged = true;
            }

            const bool meshChanged = DrawTerrainAssetPicker(
                "Mesh",
                "PickFoliageTypeMesh",
                m_assetDatabase,
                Asset::GenaAssetType::Mesh,
                type.mesh);
            dataChanged |= meshChanged;

            const FoliageMeshSlotLayout slotLayout = type.mesh.IsValid()
                ? resolveFoliageMeshSlotLayout(type.mesh)
                : FoliageMeshSlotLayout{};
            const u32 resolvedMaterialSlotCount = slotLayout.slotCount;
            const u32 materialSlotCount = (resolvedMaterialSlotCount > 0u)
                ? resolvedMaterialSlotCount
                : static_cast<u32>(std::max<usize>(type.materialSlots.size(), 1u));
            if (type.materialSlots.size() < static_cast<usize>(materialSlotCount))
            {
                type.materialSlots.resize(static_cast<usize>(materialSlotCount), Asset::AssetID::Invalid());
                dataChanged = true;
            }
            else if (resolvedMaterialSlotCount > 0u
                && type.materialSlots.size() != static_cast<usize>(materialSlotCount))
            {
                type.materialSlots.resize(static_cast<usize>(materialSlotCount), Asset::AssetID::Invalid());
                dataChanged = true;
            }
            if (!type.materialSlots.empty()
                && !type.materialSlots[0].IsValid()
                && type.material.IsValid())
            {
                type.materialSlots[0] = type.material;
                dataChanged = true;
            }

            ImGui::Text("Material Slots: %u", materialSlotCount);
            if (!slotLayout.slots.empty())
            {
                for (const FoliageMeshSlotLayout::Slot& slotInfo : slotLayout.slots)
                {
                    if (slotInfo.slotIndex >= type.materialSlots.size())
                    {
                        continue;
                    }

                    char slotLabel[160] = {};
                    if (!slotInfo.label.empty())
                    {
                        std::snprintf(
                            slotLabel,
                            sizeof(slotLabel),
                            "Material Slot %u (%s)",
                            slotInfo.slotIndex,
                            slotInfo.label.c_str());
                    }
                    else
                    {
                        std::snprintf(slotLabel, sizeof(slotLabel), "Material Slot %u", slotInfo.slotIndex);
                    }

                    char slotPickerKey[96] = {};
                    std::snprintf(
                        slotPickerKey,
                        sizeof(slotPickerKey),
                        "PickFoliageTypeMaterialSlot_%u",
                        slotInfo.slotIndex);
                    dataChanged |= DrawTerrainAssetPicker(
                        slotLabel,
                        slotPickerKey,
                        m_assetDatabase,
                        Asset::GenaAssetType::Material,
                        type.materialSlots[slotInfo.slotIndex]);
                }
            }
            else
            {
                for (u32 slotIndex = 0u; slotIndex < materialSlotCount; ++slotIndex)
                {
                    char slotLabel[64] = {};
                    std::snprintf(slotLabel, sizeof(slotLabel), "Material Slot %u", slotIndex);
                    char slotPickerKey[96] = {};
                    std::snprintf(slotPickerKey, sizeof(slotPickerKey), "PickFoliageTypeMaterialSlot_%u", slotIndex);
                    dataChanged |= DrawTerrainAssetPicker(
                        slotLabel,
                        slotPickerKey,
                        m_assetDatabase,
                        Asset::GenaAssetType::Material,
                        type.materialSlots[slotIndex]);
                }
            }
            type.material = !type.materialSlots.empty()
                ? type.materialSlots[0]
                : Asset::AssetID::Invalid();

            const char* renderTypeLabel = Scene::IsProceduralGrassRenderType(type.renderType)
                ? "Procedural Grass"
                : "Mesh";
            if (ImGui::BeginCombo("Render Type", renderTypeLabel))
            {
                const bool meshSelected = (type.renderType == Scene::FoliageRenderType::Mesh);
                if (ImGui::Selectable("Mesh", meshSelected))
                {
                    type.renderType = Scene::FoliageRenderType::Mesh;
                    dataChanged = true;
                }
                if (meshSelected)
                {
                    ImGui::SetItemDefaultFocus();
                }

                const bool grassSelected = Scene::IsProceduralGrassRenderType(type.renderType);
                if (ImGui::Selectable("Procedural Grass", grassSelected))
                {
                    type.renderType = Scene::FoliageRenderType::Grass;
                    Scene::ApplyFoliageTypeDefaults(type);
                    dataChanged = true;
                }
                if (grassSelected)
                {
                    ImGui::SetItemDefaultFocus();
                }

                ImGui::EndCombo();
            }

            if (BeginPropertyGrid("FoliageTypeTransforms"))
            {
                dataChanged |= DrawPropertyDragFloat("Min Scale", &type.minScale, 0.01f, 0.0f, 1000.0f, "%.2f");
                dataChanged |= DrawPropertyDragFloat("Max Scale", &type.maxScale, 0.01f, 0.0f, 1000.0f, "%.2f");
                dataChanged |= DrawPropertyDragFloat("Min Slope", &type.minSlope, 0.25f, 0.0f, 90.0f, "%.2f");
                dataChanged |= DrawPropertyDragFloat("Max Slope", &type.maxSlope, 0.25f, 0.0f, 90.0f, "%.2f");
                dataChanged |= DrawPropertyDragFloat("Min Height", &type.minHeight, 1.0f, -100000.0f, 100000.0f, "%.2f");
                dataChanged |= DrawPropertyDragFloat("Max Height", &type.maxHeight, 1.0f, -100000.0f, 100000.0f, "%.2f");
                EndPropertyGrid();
            }

            const bool isProceduralGrassType = Scene::IsProceduralGrassRenderType(type.renderType);
            if (!isProceduralGrassType)
            {
                if (BeginInspectorSection({"FoliageMeshSettings", "Mesh Foliage", nullptr, "Paint Density controls placement attempts per stroke. Min Spacing only rejects candidates that land too close.", true}))
                {
                    if (BeginPropertyGrid("FoliageMeshGrid"))
                    {
                        dataChanged |= DrawPropertyDragFloat("Paint Density", &type.density, 0.01f, 0.0f, 1000.0f, "%.2f");
                        dataChanged |= DrawPropertyDragFloat("Min Spacing", &type.minSpacing, 0.01f, 0.0f, 1000.0f, "%.2f");
                        dataChanged |= DrawPropertyCheckbox("Random Yaw", &type.randomYaw);
                        dataChanged |= DrawPropertyCheckbox("Align To Surface", &type.alignToSurface);
                        dataChanged |= DrawPropertyCheckbox("Cast Shadows", &type.castShadows);
                        dataChanged |= DrawPropertyCheckbox("Enable Collisions", &type.enableCollisions);
                        dataChanged |= DrawPropertyCheckbox("Paint On Terrain", &type.paintOnTerrain);
                        dataChanged |= DrawPropertyCheckbox("Paint On Static Meshes", &type.paintOnStaticMeshes);
                        dataChanged |= DrawPropertyDragFloat("Cull Start Distance", &type.cullStartDistance, 1.0f, 0.0f, 1000000.0f, "%.2f");
                        dataChanged |= DrawPropertyDragFloat("Cull End Distance", &type.cullEndDistance, 1.0f, 0.0f, 1000000.0f, "%.2f");
                        dataChanged |= DrawPropertyCheckbox("Use Layer Mask", &type.useLayerMask);
                        EndPropertyGrid();
                    }

                    ImGui::BeginDisabled(!type.useLayerMask || !type.paintOnTerrain);
                    if (BeginPropertyGrid("FoliageMeshLayerGrid"))
                    {
                        dataChanged |= DrawPropertyDragInt("Terrain Layer Index", &type.terrainLayerIndex, 1.0f, 0, 1000);
                        dataChanged |= DrawPropertyDragFloat("Minimum Layer Weight", &type.minLayerWeight, 0.01f, 0.0f, 1.0f, "%.2f");
                        EndPropertyGrid();
                    }
                    ImGui::EndDisabled();
                    if (type.useLayerMask)
                    {
                        ImGui::Text("Layer masks only affect terrain placement.");
                    }
                    EndInspectorSection();
                }
            }
            else
            {
                type.castShadows = false;
                type.enableCollisions = false;
                type.enableCollision = false;
                type.selectable = false;

                if (BeginInspectorSection({"FoliageProceduralGrassSettings", "Procedural Grass", nullptr, nullptr, true}))
                {
                    dataChanged |= DrawTerrainAssetPicker(
                        "Shader",
                        "PickFoliageTypeGrassShader",
                        m_assetDatabase,
                        Asset::GenaAssetType::Shader,
                        type.grassShader);
                    if (BeginPropertyGrid("FoliageGrassGrid"))
                    {
                        dataChanged |= DrawPropertyDragFloat("Base Grass Density", &type.proceduralBaseDensity, 0.01f, 0.01f, std::numeric_limits<float>::max(), "%.2f");
                        dataChanged |= DrawPropertyDragFloat("Cell Size", &type.proceduralCellSize, 0.5f, 1.0f, 256.0f, "%.1f");
                        dataChanged |= DrawPropertyDragFloat("Cull Distance", &type.proceduralCullDistance, 1.0f, 10.0f, 500.0f, "%.1f");
                        dataChanged |= DrawPropertyDragFloat("Fade Distance", &type.proceduralFadeDistance, 1.0f, 0.0f, 250.0f, "%.1f");
                        dataChanged |= DrawPropertyDragInt("Seed", reinterpret_cast<int*>(&type.proceduralSeed), 1.0f, 0, 999999);
                        dataChanged |= DrawPropertyCheckbox("Random Yaw", &type.randomYaw);
                        EndPropertyGrid();
                    }
                    EndInspectorSection();
                }

                const char* spawnModeLabels[] = { "Automatic", "Painted Inclusion", "Automatic With Exclusion", "Automatic With Inclusion & Exclusion" };
                int currentSpawnMode = static_cast<int>(type.proceduralSpawnMode);
                if (ImGui::BeginCombo("Spawn Mode", spawnModeLabels[currentSpawnMode]))
                {
                    for (int i = 0; i < 4; ++i)
                    {
                        const bool isSelected = (currentSpawnMode == i);
                        if (ImGui::Selectable(spawnModeLabels[i], isSelected))
                        {
                            type.proceduralSpawnMode = static_cast<Scene::GrassSpawnMode>(i);
                            dataChanged = true;
                        }
                        if (isSelected)
                        {
                            ImGui::SetItemDefaultFocus();
                        }
                    }
                    ImGui::EndCombo();
                }

                if (ImGui::TreeNodeEx("Grass Chunking", ImGuiTreeNodeFlags_DefaultOpen))
                {
                    dataChanged |= ImGui::DragInt("Cells Per Render Chunk", reinterpret_cast<int*>(&type.cellsPerRenderChunk), 1.0f, 1, 32);
                    dataChanged |= ImGui::Checkbox("Enable Chunk Frustum Culling", &type.enableChunkFrustumCulling);
                    dataChanged |= ImGui::Checkbox("Enable Chunk LOD", &type.enableChunkLOD);
                    dataChanged |= ImGui::DragFloat("Generation Radius Extra", &type.proceduralGenerationRadiusExtra, 1.0f, 0.0f, 500.0f, "%.1f");
                    dataChanged |= ImGui::DragFloat("Unload Hysteresis", &type.proceduralChunkUnloadHysteresis, 1.0f, 0.0f, 500.0f, "%.1f");
                    dataChanged |= ImGui::DragFloat("Chunk Bounds Padding", &type.proceduralChunkBoundsPadding, 0.25f, 0.0f, 100.0f, "%.2f");
                    dataChanged |= ImGui::DragInt("Max Total GPU Grass Instances", reinterpret_cast<int*>(&type.maxTotalGpuGrassInstances), 1024.0f, 1024, 1048576);
                    ImGui::TreePop();
                }

                if (ImGui::TreeNodeEx("Distribution", ImGuiTreeNodeFlags_DefaultOpen))
                {
                    dataChanged |= ImGui::DragFloat("Jitter Strength##Distribution", &type.proceduralJitterStrength, 0.01f, 0.0f, 1.0f, "%.2f");
                    dataChanged |= ImGui::DragFloat("Cell Random Offset Strength", &type.cellRandomOffsetStrength, 0.01f, 0.0f, 2.0f, "%.2f");
                    dataChanged |= ImGui::DragFloat("Grass Surface Offset", &type.proceduralSurfaceOffset, 0.001f, 0.0f, 0.05f, "%.3f");
                    dataChanged |= ImGui::Checkbox("Random Yaw##Distribution", &type.randomYaw);
                    ImGui::TreePop();
                }

                if (ImGui::TreeNodeEx("Grass LOD Levels", ImGuiTreeNodeFlags_DefaultOpen))
                {
                    for (usize lodIndex = 0u; lodIndex < type.lodLevels.size(); ++lodIndex)
                    {
                        type.lodLevels[lodIndex].name = "LOD " + std::to_string(lodIndex);
                    }

                    int removeLodIndex = -1;
                    for (int lodIndex = 0; lodIndex < static_cast<int>(type.lodLevels.size()); ++lodIndex)
                    {
                        Scene::ProceduralGrassLODLevel& lod = type.lodLevels[static_cast<usize>(lodIndex)];
                        ImGui::PushID(6000 + lodIndex);
                        const std::string nodeLabel = lod.name + "##GrassLodNode";
                        if (ImGui::TreeNodeEx(nodeLabel.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
                        {
                            dataChanged |= ImGui::DragFloat("Start Distance", &lod.startDistance, 1.0f, 0.0f, 5000.0f, "%.1f");
                            dataChanged |= ImGui::DragFloat("Density Reduction", &lod.densityMultiplier, 0.01f, 0.0f, 1.0f, "%.2f");
                            dataChanged |= ImGui::DragFloat("Min Scale", &lod.minScale, 0.01f, 0.0f, 1000.0f, "%.2f");
                            dataChanged |= ImGui::DragFloat("Max Scale", &lod.maxScale, 0.01f, 0.0f, 1000.0f, "%.2f");

                            char lodMeshPopupId[64] = {};
                            std::snprintf(lodMeshPopupId, sizeof(lodMeshPopupId), "PickGrassLodMesh_%d", lodIndex);
                            dataChanged |= DrawTerrainAssetPicker(
                                "LOD Mesh Override",
                                lodMeshPopupId,
                                m_assetDatabase,
                                Asset::GenaAssetType::Mesh,
                                lod.mesh);

                            int lodMaterialSlotCount = static_cast<int>(lod.materialSlots.size());
                            if (ImGui::DragInt("LOD Material Slot Count", &lodMaterialSlotCount, 1.0f, 0, 16))
                            {
                                lodMaterialSlotCount = std::clamp(lodMaterialSlotCount, 0, 16);
                                lod.materialSlots.resize(static_cast<usize>(lodMaterialSlotCount), Asset::AssetID::Invalid());
                                dataChanged = true;
                            }

                            for (int slotIndex = 0; slotIndex < lodMaterialSlotCount; ++slotIndex)
                            {
                                char slotLabel[64] = {};
                                std::snprintf(slotLabel, sizeof(slotLabel), "LOD Material Slot %d", slotIndex);
                                char slotPopupId[64] = {};
                                std::snprintf(slotPopupId, sizeof(slotPopupId), "PickGrassLodMaterial_%d_%d", lodIndex, slotIndex);
                                dataChanged |= DrawTerrainAssetPicker(
                                    slotLabel,
                                    slotPopupId,
                                    m_assetDatabase,
                                    Asset::GenaAssetType::Material,
                                    lod.materialSlots[static_cast<usize>(slotIndex)]);
                            }

                            char lodMaterialPopupId[64] = {};
                            std::snprintf(lodMaterialPopupId, sizeof(lodMaterialPopupId), "PickGrassLodFallbackMaterial_%d", lodIndex);
                            dataChanged |= DrawTerrainAssetPicker(
                                "LOD Material Fallback",
                                lodMaterialPopupId,
                                m_assetDatabase,
                                Asset::GenaAssetType::Material,
                                lod.material);
                            if (!lod.materialSlots.empty())
                            {
                                lod.material = lod.materialSlots[0];
                            }

                            dataChanged |= ImGui::Checkbox("Enabled", &lod.enabled);
                            if (ImGui::Button("Remove##GrassLodRemove"))
                            {
                                removeLodIndex = lodIndex;
                            }
                            ImGui::TreePop();
                        }
                        ImGui::PopID();
                    }

                    if (removeLodIndex >= 0 && removeLodIndex < static_cast<int>(type.lodLevels.size()))
                    {
                        type.lodLevels.erase(type.lodLevels.begin() + removeLodIndex);
                        dataChanged = true;
                    }

                    if (ImGui::Button("Add LOD"))
                    {
                        Scene::ProceduralGrassLODLevel lod{};
                        lod.name = "LOD " + std::to_string(type.lodLevels.size());
                        if (!type.lodLevels.empty())
                        {
                            float maxStartDistance = 0.0f;
                            for (const Scene::ProceduralGrassLODLevel& existingLod : type.lodLevels)
                            {
                                maxStartDistance = std::max(maxStartDistance, existingLod.startDistance);
                            }

                            lod.startDistance = maxStartDistance + 25.0f;
                            lod.densityMultiplier = type.lodLevels.back().densityMultiplier;
                            lod.minScale = type.lodLevels.back().minScale;
                            lod.maxScale = type.lodLevels.back().maxScale;
                            lod.mesh = type.lodLevels.back().mesh;
                            lod.material = type.lodLevels.back().material;
                            lod.materialSlots = type.lodLevels.back().materialSlots;
                        }
                        else
                        {
                            lod.minScale = type.maxScale;
                            lod.maxScale = type.maxScale;
                        }
                        type.lodLevels.push_back(lod);
                        dataChanged = true;
                    }

                    ImGui::TreePop();
                }

                dataChanged |= ImGui::DragInt("Mask Resolution", reinterpret_cast<int*>(&type.proceduralDensityMapResolution), 16, 64, 2048);

                const char* maskModeLabels[] = { "Inclusion", "Exclusion" };
                int currentMaskPaintMode = static_cast<int>(m_foliageEditorState.grassMaskPaintMode);
                if (ImGui::BeginCombo("Paint Mask", maskModeLabels[currentMaskPaintMode]))
                {
                    for (int i = 0; i < 2; ++i)
                    {
                        const bool isSelected = (currentMaskPaintMode == i);
                        if (ImGui::Selectable(maskModeLabels[i], isSelected))
                        {
                            m_foliageEditorState.grassMaskPaintMode = static_cast<Scene::GrassMaskPaintMode>(i);
                        }
                        if (isSelected)
                        {
                            ImGui::SetItemDefaultFocus();
                        }
                    }
                    ImGui::EndCombo();
                }

                const char* blendModeLabels[] = { "Any", "All", "Weighted Sum" };
                int currentBlendMode = static_cast<int>(type.proceduralLayerBlendMode);
                if (ImGui::BeginCombo("Layer Blend Mode", blendModeLabels[currentBlendMode]))
                {
                    for (int i = 0; i < 3; ++i)
                    {
                        const bool isSelected = (currentBlendMode == i);
                        if (ImGui::Selectable(blendModeLabels[i], isSelected))
                        {
                            type.proceduralLayerBlendMode = static_cast<Scene::GrassLayerBlendMode>(i);
                            dataChanged = true;
                        }
                        if (isSelected)
                        {
                            ImGui::SetItemDefaultFocus();
                        }
                    }
                    ImGui::EndCombo();
                }

                if (ImGui::TreeNodeEx("Terrain Layer Masks", ImGuiTreeNodeFlags_DefaultOpen))
                {
                    int removeLayerIndex = -1;
                    for (int layerIdx = 0; layerIdx < static_cast<int>(type.proceduralAllowedTerrainLayers.size()); ++layerIdx)
                    {
                        auto& layerMask = type.proceduralAllowedTerrainLayers[static_cast<usize>(layerIdx)];
                        ImGui::PushID(layerIdx + 5000);

                        const char* layerMaskModeLabels[] = { "Include", "Exclude" };
                        int currentLayerMaskMode = std::clamp(static_cast<int>(layerMask.mode), 0, 1);
                        ImGui::SetNextItemWidth(90);
                        if (ImGui::BeginCombo("Mode", layerMaskModeLabels[currentLayerMaskMode]))
                        {
                            for (int modeIndex = 0; modeIndex < 2; ++modeIndex)
                            {
                                const bool isSelected = (currentLayerMaskMode == modeIndex);
                                if (ImGui::Selectable(layerMaskModeLabels[modeIndex], isSelected))
                                {
                                    layerMask.mode = static_cast<Scene::GrassLayerMaskMode>(modeIndex);
                                    dataChanged = true;
                                }
                                if (isSelected)
                                {
                                    ImGui::SetItemDefaultFocus();
                                }
                            }
                            ImGui::EndCombo();
                        }
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(120);
                        dataChanged |= ImGui::InputInt("Layer Index", &layerMask.layerIndex);
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(80);
                        dataChanged |= ImGui::DragFloat("Min Weight", &layerMask.minWeight, 0.01f, 0.0f, 1.0f, "%.2f");
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(80);
                        dataChanged |= ImGui::DragFloat("Influence", &layerMask.influence, 0.01f, 0.0f, 5.0f, "%.2f");

                        if (ImGui::Button("Remove##ProceduralLayerRemove"))
                        {
                            removeLayerIndex = layerIdx;
                        }
                        ImGui::Separator();
                        ImGui::PopID();
                    }

                    if (removeLayerIndex >= 0)
                    {
                        type.proceduralAllowedTerrainLayers.erase(
                            type.proceduralAllowedTerrainLayers.begin() + removeLayerIndex);
                        dataChanged = true;
                    }

                    if (ImGui::Button("Add Layer Mask##AddProceduralLayer"))
                    {
                        Scene::GrassLayerMask newMask;
                        newMask.layerIndex = static_cast<int>(type.proceduralAllowedTerrainLayers.size());
                        type.proceduralAllowedTerrainLayers.push_back(newMask);
                        dataChanged = true;
                    }

                    ImGui::TreePop();
                }

                if (ImGui::TreeNode("Grass Float Parameters"))
                {
                    int removeFloatIndex = -1;
                    for (int parameterIndex = 0;
                         parameterIndex < static_cast<int>(type.grassFloatParameters.size());
                         ++parameterIndex)
                    {
                        Scene::FoliageType::GrassFloatParameter& parameter =
                            type.grassFloatParameters[static_cast<usize>(parameterIndex)];
                        ImGui::PushID(parameterIndex);

                        char parameterNameBuffer[64] = {};
                        std::snprintf(parameterNameBuffer, sizeof(parameterNameBuffer), "%s", parameter.name.c_str());
                        if (ImGui::InputText("Name##GrassFloatName", parameterNameBuffer, sizeof(parameterNameBuffer)))
                        {
                            parameter.name = (parameterNameBuffer[0] != '\0') ? parameterNameBuffer : "Float";
                            dataChanged = true;
                        }
                        if (ImGui::DragFloat("Value##GrassFloatValue", &parameter.value, 0.01f, -100000.0f, 100000.0f, "%.3f"))
                        {
                            dataChanged = true;
                        }
                        if (ImGui::Button("Remove##GrassFloatRemove"))
                        {
                            removeFloatIndex = parameterIndex;
                        }
                        ImGui::Separator();

                        ImGui::PopID();
                    }

                    if (removeFloatIndex >= 0)
                    {
                        type.grassFloatParameters.erase(
                            type.grassFloatParameters.begin() + removeFloatIndex);
                        dataChanged = true;
                    }

                    if (ImGui::Button("Add Float Parameter##AddGrassFloat"))
                    {
                        type.grassFloatParameters.push_back(Scene::FoliageType::GrassFloatParameter{});
                        dataChanged = true;
                    }

                    ImGui::TreePop();
                }

                if (ImGui::TreeNode("Grass Vector Parameters"))
                {
                    int removeVectorIndex = -1;
                    for (int parameterIndex = 0;
                         parameterIndex < static_cast<int>(type.grassVectorParameters.size());
                         ++parameterIndex)
                    {
                        Scene::FoliageType::GrassVectorParameter& parameter =
                            type.grassVectorParameters[static_cast<usize>(parameterIndex)];
                        ImGui::PushID(parameterIndex + 1000);

                        char parameterNameBuffer[64] = {};
                        std::snprintf(parameterNameBuffer, sizeof(parameterNameBuffer), "%s", parameter.name.c_str());
                        if (ImGui::InputText("Name##GrassVectorName", parameterNameBuffer, sizeof(parameterNameBuffer)))
                        {
                            parameter.name = (parameterNameBuffer[0] != '\0') ? parameterNameBuffer : "Vector";
                            dataChanged = true;
                        }

                        float value[4] = {
                            parameter.value.x,
                            parameter.value.y,
                            parameter.value.z,
                            parameter.value.w,
                        };
                        if (ImGui::DragFloat4("Value##GrassVectorValue", value, 0.01f, -100000.0f, 100000.0f, "%.3f"))
                        {
                            parameter.value = glm::vec4(value[0], value[1], value[2], value[3]);
                            dataChanged = true;
                        }

                        if (ImGui::Button("Remove##GrassVectorRemove"))
                        {
                            removeVectorIndex = parameterIndex;
                        }
                        ImGui::Separator();

                        ImGui::PopID();
                    }

                    if (removeVectorIndex >= 0)
                    {
                        type.grassVectorParameters.erase(
                            type.grassVectorParameters.begin() + removeVectorIndex);
                        dataChanged = true;
                    }

                    if (ImGui::Button("Add Vector Parameter##AddGrassVector"))
                    {
                        type.grassVectorParameters.push_back(Scene::FoliageType::GrassVectorParameter{});
                        dataChanged = true;
                    }

                    ImGui::TreePop();
                }

                if (ImGui::TreeNode("Grass Texture Parameters"))
                {
                    int removeTextureIndex = -1;
                    for (int parameterIndex = 0;
                         parameterIndex < static_cast<int>(type.grassTextureParameters.size());
                         ++parameterIndex)
                    {
                        Scene::FoliageType::GrassTextureParameter& parameter =
                            type.grassTextureParameters[static_cast<usize>(parameterIndex)];
                        ImGui::PushID(parameterIndex + 2000);

                        char parameterNameBuffer[64] = {};
                        std::snprintf(parameterNameBuffer, sizeof(parameterNameBuffer), "%s", parameter.name.c_str());
                        if (ImGui::InputText("Name##GrassTextureName", parameterNameBuffer, sizeof(parameterNameBuffer)))
                        {
                            parameter.name = (parameterNameBuffer[0] != '\0') ? parameterNameBuffer : "Texture";
                            dataChanged = true;
                        }

                        char pickerKey[64] = {};
                        std::snprintf(pickerKey, sizeof(pickerKey), "PickGrassTextureParameter_%d", parameterIndex);
                        dataChanged |= DrawTerrainAssetPicker(
                            "Texture##GrassTextureAsset",
                            pickerKey,
                            m_assetDatabase,
                            Asset::GenaAssetType::Texture,
                            parameter.texture);

                        if (ImGui::Button("Remove##GrassTextureRemove"))
                        {
                            removeTextureIndex = parameterIndex;
                        }
                        ImGui::Separator();

                        ImGui::PopID();
                    }

                    if (removeTextureIndex >= 0)
                    {
                        type.grassTextureParameters.erase(
                            type.grassTextureParameters.begin() + removeTextureIndex);
                        dataChanged = true;
                    }

                    if (ImGui::Button("Add Texture Parameter##AddGrassTexture"))
                    {
                        type.grassTextureParameters.push_back(Scene::FoliageType::GrassTextureParameter{});
                        dataChanged = true;
                    }

                    ImGui::TreePop();
                }
            }

            type.density = std::max(type.density, 0.0f);
            type.minScale = std::max(type.minScale, 0.0f);
            type.maxScale = std::max(type.maxScale, type.minScale);
            for (Scene::ProceduralGrassLODLevel& lod : type.lodLevels)
            {
                lod.minScale = std::max(lod.minScale, 0.0f);
                lod.maxScale = std::max(lod.maxScale, lod.minScale);
            }
            type.minSpacing = std::max(type.minSpacing, 0.0f);
            type.minSlope = std::clamp(type.minSlope, 0.0f, 90.0f);
            type.maxSlope = std::clamp(type.maxSlope, type.minSlope, 90.0f);
            type.maxHeight = std::max(type.maxHeight, type.minHeight);
            type.cullStartDistance = std::max(type.cullStartDistance, 0.0f);
            type.cullEndDistance = std::max(type.cullEndDistance, type.cullStartDistance);
            type.minLayerWeight = std::clamp(type.minLayerWeight, 0.0f, 1.0f);
        }
        EndInspectorSection();
    }

    if (BeginInspectorSection({"FoliageTypeListSection", "Foliage Types", nullptr, nullptr, true}))
    {
        int removeIndex = -1;
        if (ImGui::BeginChild("FoliageTypeList", ImVec2(0.0f, 240.0f), true))
        {
            for (int i = 0; i < static_cast<int>(foliage.foliageTypes.size()); ++i)
            {
                Scene::FoliageType& type = foliage.foliageTypes[static_cast<usize>(i)];
                ImGui::PushID(i);

                ImGui::Text("%s", type.name.c_str());
                ImGui::SameLine();

                if (ImGui::Button("Select", ImVec2(56.0f, 0.0f)))
                {
                    m_foliageEditorState.selectedFoliageType = i;
                }
                ImGui::SameLine();

                if (ImGui::Checkbox("Enabled", &type.enabled))
                {
                    dataChanged = true;
                }
                ImGui::SameLine();

                if (ImGui::Button("Remove", ImVec2(60.0f, 0.0f)))
                {
                    removeIndex = i;
                }

                ImGui::Separator();
                ImGui::PopID();
            }
        }
        ImGui::EndChild();

            if (removeIndex >= 0 && removeIndex < static_cast<int>(foliage.foliageTypes.size()))
        {
            foliage.foliageTypes.erase(foliage.foliageTypes.begin() + removeIndex);
            dataChanged = true;
            fullRebuildRequested = true;

            if (foliage.foliageTypes.empty())
            {
                m_foliageEditorState.selectedFoliageType = -1;
            }
            else if (m_foliageEditorState.selectedFoliageType >= static_cast<int>(foliage.foliageTypes.size()))
            {
                m_foliageEditorState.selectedFoliageType = static_cast<int>(foliage.foliageTypes.size()) - 1;
            }
        }
        EndInspectorSection();
    }

    if (BeginInspectorSection({"FoliageAddType", "Add Foliage Type", nullptr, nullptr, true}))
    {
        if (ImGui::Button("Add Foliage Type##AddFoliageTypeButton", ImVec2(-1.0f, 0.0f)))
        {
            Scene::FoliageType type{};
            const int typeNumber = static_cast<int>(foliage.foliageTypes.size()) + 1;
            type.name = "Foliage " + std::to_string(typeNumber);
            Scene::ApplyFoliageTypeDefaults(type);
            foliage.foliageTypes.push_back(std::move(type));
            m_foliageEditorState.selectedFoliageType = static_cast<int>(foliage.foliageTypes.size()) - 1;
            dataChanged = true;
            fullRebuildRequested = true;
        }
        EndInspectorSection();
    }

    if (BeginInspectorSection({"FoliagePerformanceStats", "Debug / Performance", nullptr, nullptr, true}))
    {
        ZoneScopedN("Grass UI/debug overlay");
        const Scene::TerrainFoliageComponent::PerformanceStats& stats = foliage.stats;
        u32 debugRowCount = 0u;
#define GEN_FOLIAGE_STAT_ROW(...) do { ImGui::Text(__VA_ARGS__); ++debugRowCount; } while (0)
        GEN_FOLIAGE_STAT_ROW("Total Foliage Instances: %u", stats.totalInstances);
        GEN_FOLIAGE_STAT_ROW("Visible Foliage Instances: %u", stats.visibleInstances);
        GEN_FOLIAGE_STAT_ROW("Visible Grass Instances: %u", stats.visibleGrassInstances);
        GEN_FOLIAGE_STAT_ROW("Culled Foliage Instances: %u", stats.culledInstances);
        GEN_FOLIAGE_STAT_ROW("Grass Instance Count: %u", stats.grassInstanceCount);
        GEN_FOLIAGE_STAT_ROW("Tree Instance Count: %u", stats.treeInstanceCount);
        GEN_FOLIAGE_STAT_ROW("Foliage Draw Calls (Grouped): %u", stats.foliageDrawCalls);
        GEN_FOLIAGE_STAT_ROW("Foliage Batches: %u", stats.foliageBatches);
        GEN_FOLIAGE_STAT_ROW("Foliage Cells Total: %u", stats.totalCells);
        GEN_FOLIAGE_STAT_ROW("Grass Cells Total: %u", stats.grassCellsTotal);
        GEN_FOLIAGE_STAT_ROW("Foliage Cells Visible: %u", stats.visibleCells);
        GEN_FOLIAGE_STAT_ROW("Grass Cells Visible: %u", stats.visibleGrassCells);
        GEN_FOLIAGE_STAT_ROW("Grass Cells Checked/Frame: %u", stats.grassCellsChecked);
        GEN_FOLIAGE_STAT_ROW("Dirty Foliage Cells: %u", stats.dirtyCells);
        GEN_FOLIAGE_STAT_ROW("Cell Batches Rebuilt: %u", stats.rebuiltCellBatches);
        GEN_FOLIAGE_STAT_ROW("Grass Cell Batches Rebuilt: %u", stats.rebuiltGrassBatches);
        GEN_FOLIAGE_STAT_ROW("Instances Submitted: %u", stats.submittedInstances);
        GEN_FOLIAGE_STAT_ROW("Skipped By Cell Culling: %u", stats.skippedByCellCulling);
        GEN_FOLIAGE_STAT_ROW("Instance Buffer Uploads/Frame: %u", stats.instanceBufferUploads);
        GEN_FOLIAGE_STAT_ROW("Grass Instance Buffer Uploads/Frame: %u", stats.grassInstanceBufferUploads);
        GEN_FOLIAGE_STAT_ROW("Upload Bytes/Frame: %llu", static_cast<unsigned long long>(stats.uploadBytes));
        GEN_FOLIAGE_STAT_ROW("Grass Upload Bytes/Frame: %llu", static_cast<unsigned long long>(stats.grassUploadBytes));
        GEN_FOLIAGE_STAT_ROW("Vector Reallocations/Frame: %u", stats.vectorReallocations);
        GEN_FOLIAGE_STAT_ROW("Descriptor Updates/Frame: %u", stats.descriptorUpdates);
        GEN_FOLIAGE_STAT_ROW("Material Binds/Frame: %u", stats.materialBinds);
        GEN_FOLIAGE_STAT_ROW("Shader Binds/Frame: %u", stats.shaderBinds);
        GEN_FOLIAGE_STAT_ROW("Grass Sorting Count: %u", stats.grassSortingCount);
        GEN_FOLIAGE_STAT_ROW("Grass Collision Registrations: %u", stats.grassCollisionRegistrations);
        GEN_FOLIAGE_STAT_ROW("Grass Physics/Raycast Registrations: %u", stats.grassRaycastRegistrations);
        GEN_FOLIAGE_STAT_ROW("Grass Debug Rows Drawn: %u", stats.grassDebugRowsDrawn);
        GEN_FOLIAGE_STAT_ROW("Shadow-Casting Instances: %u", stats.shadowCastingInstances);
        GEN_FOLIAGE_STAT_ROW("Foliage Shadow Draw Calls: %u", stats.foliageShadowDrawCalls);
        GEN_FOLIAGE_STAT_ROW("Grass Shadow Draw Calls: %u", stats.grassShadowDrawCalls);

        GEN_FOLIAGE_STAT_ROW("--- Procedural Grass ---");
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Tiles Active: %u", stats.proceduralActiveTiles);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Tiles Visible: %u", stats.proceduralVisibleTiles);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Tiles Dirty: %u", stats.proceduralDirtyTiles);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Instances Generated: %u", stats.proceduralGeneratedInstances);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Render Groups: %u", stats.proceduralRenderGroups);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Draw Calls: %u", stats.proceduralDrawCalls);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Instanced Draws: %u", stats.proceduralInstancedDrawCalls);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Avg Instances/Draw: %.2f", stats.proceduralAverageInstancesPerDraw);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Instances Submitted: %u", stats.proceduralSubmittedInstances);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Buffer Uploads: %u", stats.proceduralInstanceBufferUploads);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Upload Bytes: %llu", static_cast<unsigned long long>(stats.proceduralUploadBytes));
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Dispatch Count: %u", stats.proceduralGrassDispatchCount);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Compute Dispatch Count: %u", stats.proceduralGrassComputeDispatchCount);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Candidate Render Chunks: %u", stats.proceduralGrassCandidateRenderChunks);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Visible Render Chunks: %u", stats.proceduralGrassVisibleRenderChunks);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Frustum Culled Chunks: %u", stats.proceduralGrassFrustumCulledChunks);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Distance Culled Chunks: %u", stats.proceduralGrassDistanceCulledChunks);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Active Render Chunks: %u", stats.proceduralGrassActiveRenderChunks);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Chunks Activated: %u", stats.proceduralGrassChunkActivatedCount);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Chunks Deactivated: %u", stats.proceduralGrassChunkDeactivatedCount);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Candidate Count: %u", stats.proceduralGrassCandidateCount);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Accepted Count: %u", stats.proceduralGrassAcceptedCount);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Dropped Instances: %u", stats.proceduralGrassDroppedInstances);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Total GPU Reserved Instance Budget: %u", stats.proceduralGrassTotalGpuReservedInstanceBudget);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Max Total GPU Grass Instances: %u", stats.proceduralGrassMaxTotalGpuGrassInstances);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Active Indirect Draw Count: %u", stats.proceduralGrassActiveIndirectDrawCount);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Reserved Instance Capacity: %u", stats.proceduralGrassGpuInstanceCapacity);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Max Candidate Capacity: %u", stats.proceduralGrassMaxCandidateCapacity);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Indirect Instance Count: %u", stats.proceduralGrassIndirectInstanceCount);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Buffer Overflow Flag: %u", stats.proceduralGrassBufferOverflowFlag);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Counter Overflow Flag: %u", stats.proceduralGrassCounterOverflowFlag);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Reject OutOfBounds: %u", stats.proceduralGrassRejectOutOfBounds);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Reject Inclusion: %u", stats.proceduralGrassRejectInclusion);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Reject Exclusion: %u", stats.proceduralGrassRejectExclusion);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Reject Layer: %u", stats.proceduralGrassRejectLayer);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Reject Patch: %u", stats.proceduralGrassRejectPatch);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Reject Height: %u", stats.proceduralGrassRejectHeight);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Reject Slope: %u", stats.proceduralGrassRejectSlope);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Reject Density: %u", stats.proceduralGrassRejectDensity);
        for (usize lodIndex = 0u; lodIndex < stats.proceduralGrassLodChunkCounts.size(); ++lodIndex)
        {
            GEN_FOLIAGE_STAT_ROW(
                "Procedural Grass LOD %u Chunk Count: %u",
                static_cast<unsigned int>(lodIndex),
                stats.proceduralGrassLodChunkCounts[lodIndex]);
        }
        for (usize chunkIndex = 0u; chunkIndex < std::min<usize>(stats.proceduralGrassDroppedInstancesPerChunk.size(), 8u); ++chunkIndex)
        {
            GEN_FOLIAGE_STAT_ROW(
                "Procedural Grass Dropped Instances Chunk %u: %u",
                static_cast<unsigned int>(chunkIndex),
                stats.proceduralGrassDroppedInstancesPerChunk[chunkIndex]);
        }
        GEN_FOLIAGE_STAT_ROW("Grass Jitter Strength Uploaded: %.3f", stats.proceduralGrassJitterStrengthUploaded);
        GEN_FOLIAGE_STAT_ROW("Grass Jitter Strength GPU: %.3f", stats.proceduralGrassJitterStrengthGpu);
        GEN_FOLIAGE_STAT_ROW("Grass Cell Random Offset Strength Uploaded: %.3f", stats.proceduralGrassCellRandomOffsetStrengthUploaded);
        GEN_FOLIAGE_STAT_ROW("Grass Cell Rotation Range Uploaded: %.3f", stats.proceduralGrassCellRotationRangeUploaded);
        GEN_FOLIAGE_STAT_ROW("Grass Wind Enabled Uploaded: %u", stats.proceduralGrassWindEnabledUploaded);
        GEN_FOLIAGE_STAT_ROW("Grass Wind Amplitude Uploaded: %.3f", stats.proceduralGrassWindAmplitudeUploaded);
        GEN_FOLIAGE_STAT_ROW("Grass Wind Frequency Uploaded: %.3f", stats.proceduralGrassWindFrequencyUploaded);
        GEN_FOLIAGE_STAT_ROW("Grass Wind Stiffness Uploaded: %.3f", stats.proceduralGrassWindStiffnessUploaded);
        GEN_FOLIAGE_STAT_ROW("Grass Wind Gust Uploaded: %.3f", stats.proceduralGrassWindGustStrengthUploaded);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Generation CPU: %.3f ms", stats.proceduralGenerationCpuMs);
        GEN_FOLIAGE_STAT_ROW("Procedural Grass Render Submission CPU: %.3f ms", stats.proceduralRenderSubmissionCpuMs);
        if (stats.proceduralGrassDroppedInstances > 0u
            || stats.proceduralGrassBufferOverflowFlag != 0u
            || stats.proceduralGrassCounterOverflowFlag != 0u)
        {
            ImGui::TextColored(
                ImVec4(1.0f, 0.65f, 0.2f, 1.0f),
                "Procedural Grass GPU capacity exceeded. Increase capacity or reduce density/candidates.");
            ++debugRowCount;
        }

        GEN_FOLIAGE_STAT_ROW("Foliage Update CPU Time: %.3f ms", stats.foliageUpdateCpuMs);
        GEN_FOLIAGE_STAT_ROW("Cell Culling CPU: %.3f ms", stats.cellCullCpuMs);
        GEN_FOLIAGE_STAT_ROW("Batch Rebuild CPU: %.3f ms", stats.batchRebuildCpuMs);
        GEN_FOLIAGE_STAT_ROW("Instance Upload CPU: %.3f ms", stats.instanceUploadCpuMs);
        GEN_FOLIAGE_STAT_ROW("Submission CPU: %.3f ms", stats.submissionCpuMs);
        GEN_FOLIAGE_STAT_ROW("Painting CPU: %.3f ms", stats.paintingCpuMs);
        GEN_FOLIAGE_STAT_ROW("Erase Query CPU: %.3f ms", stats.eraseQueryCpuMs);
        foliage.stats.grassDebugRowsDrawn = debugRowCount;
#undef GEN_FOLIAGE_STAT_ROW
        EndInspectorSection();
    }

    if (dataChanged)
    {
        foliage.dirty = true;
        foliage.grassVisibilityCache.dirty = true;
        foliage.grassSubmissionCache.dirty = true;
        if (fullRebuildRequested)
        {
            foliage.dirtyAllBatches = true;
        }
        else
        {
            foliage.dirtyAllBatches = false;
            const int selectedTypeIndex = m_foliageEditorState.selectedFoliageType;
            if (selectedTypeIndex >= 0
                && selectedTypeIndex < static_cast<int>(foliage.foliageTypes.size()))
            {
                const u32 dirtyType = static_cast<u32>(selectedTypeIndex);
                if (foliage.dirtyTypeSet.insert(dirtyType).second)
                {
                    foliage.dirtyTypeIndices.push_back(dirtyType);
                }

                Scene::FoliageType& editedType = foliage.foliageTypes[dirtyType];
                if (Scene::IsProceduralGrassRenderType(editedType.renderType))
                {
                    const u32 targetResolution = std::max(editedType.proceduralDensityMapResolution, 1u);
                    const usize targetTexelCount = static_cast<usize>(targetResolution) * targetResolution;
                    auto resizeMask = [targetResolution, targetTexelCount](std::vector<float>& mask)
                    {
                        if (mask.empty())
                        {
                            mask.assign(targetTexelCount, 0.0f);
                            return;
                        }
                        if (mask.size() == targetTexelCount)
                        {
                            return;
                        }
                        const u32 sourceResolution = static_cast<u32>(std::sqrt(static_cast<double>(mask.size())));
                        std::vector<float> resizedDensityMap(targetTexelCount, 0.0f);
                        if (sourceResolution > 0u && static_cast<usize>(sourceResolution) * sourceResolution == mask.size())
                        {
                            for (u32 z = 0u; z < targetResolution; ++z)
                            {
                                const u32 srcZ = (targetResolution > 1u && sourceResolution > 1u)
                                    ? static_cast<u32>(std::round(
                                        static_cast<double>(z) * static_cast<double>(sourceResolution - 1u)
                                        / static_cast<double>(targetResolution - 1u)))
                                    : 0u;
                                for (u32 x = 0u; x < targetResolution; ++x)
                                {
                                    const u32 srcX = (targetResolution > 1u && sourceResolution > 1u)
                                        ? static_cast<u32>(std::round(
                                            static_cast<double>(x) * static_cast<double>(sourceResolution - 1u)
                                            / static_cast<double>(targetResolution - 1u)))
                                        : 0u;
                                    resizedDensityMap[static_cast<usize>(z) * targetResolution + x] =
                                        mask[static_cast<usize>(srcZ) * sourceResolution + srcX];
                                }
                            }
                        }
                        mask.swap(resizedDensityMap);
                    };
                    resizeMask(editedType.proceduralInclusionMask);
                    resizeMask(editedType.proceduralExclusionMask);
                    editedType.proceduralInclusionMaskDirty = true;
                    editedType.proceduralExclusionMaskDirty = true;

                    auto proceduralTilesIt = foliage.proceduralTiles.find(dirtyType);
                    if (proceduralTilesIt != foliage.proceduralTiles.end())
                    {
                        for (auto& [tileKey, tile] : proceduralTilesIt->second)
                        {
                            (void)tileKey;
                            tile.dirty = true;
                        }
                    }
                }
            }
            else
            {
                foliage.dirtyAllBatches = true;
            }
        }
        m_state.sceneDirty = true;
    }

    ImGui::End();
}

void EditorApp::DrawSelectedTerrainUI(ECS::Entity terrainEntity)
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        ImGui::TextDisabled("Terrain editor is unavailable without an active registry.");
        return;
    }

    ECS::Registry& registry = *m_ctx->registry;
    Scene::TerrainComponent* terrain = TryGetOrRecoverTerrainComponent(registry, terrainEntity);
    if (terrain == nullptr)
    {
        ImGui::TextDisabled("Selected entity is missing its Terrain component.");
        return;
    }

    if (terrainEntity != m_lastTerrainEditorEntity)
    {
        m_lastTerrainEditorEntity = terrainEntity;
        m_terrainEditorState.activeTab = TerrainEditorState::Tab::Build;
    }

    SyncTerrainEntityPresentation(terrainEntity);

    ImGui::TextUnformatted("Terrain Paint");
    ImGui::Text("Paint terrain layers on your landscape.");
    if (const auto* name = registry.TryGetComponent<Scene::NameComponent>(terrainEntity))
    {
        ImGui::Text("Selected: %s", name->name);
    }
    ImGui::Spacing();

    const char* terrainTabs[] = { "Build", "Paint", "Manage" };
    int terrainTabIndex = static_cast<int>(m_terrainEditorState.activeTab);
    if (DrawPanelSegmentedTabs("SelectedTerrainTabs", terrainTabs, 3, &terrainTabIndex))
    {
        m_terrainEditorState.activeTab = static_cast<TerrainEditorState::Tab>(terrainTabIndex);
    }

    ImGui::Spacing();

    switch (m_terrainEditorState.activeTab)
    {
        case TerrainEditorState::Tab::Build:
            DrawTerrainBuildTab(*terrain);
            break;
        case TerrainEditorState::Tab::Paint:
            DrawTerrainPaintTab(*terrain);
            break;
        case TerrainEditorState::Tab::Manage:
            DrawTerrainManageTab(*terrain);
            break;
        default:
            DrawTerrainBuildTab(*terrain);
            break;
    }
}

void EditorApp::DrawTerrainBuildTab(Scene::TerrainComponent& terrain)
{
    if (BeginInspectorSection({"TerrainBuildToolSelection", "Tool Selection", nullptr, nullptr, true}))
    {
        const float availableWidth = ImGui::GetContentRegionAvail().x;
        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        const float buttonWidth = (availableWidth - spacing * 3.0f) / 4.0f;

        const auto drawToolButton = [&](TerrainBuildTool tool)
        {
            const bool selected = (m_terrainEditorState.buildTool == tool);
            if (selected)
            {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.19f, 0.47f, 0.29f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.23f, 0.55f, 0.34f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.15f, 0.41f, 0.26f, 1.0f));
            }

            if (ImGui::Button(GetTerrainBuildToolLabel(tool), ImVec2(buttonWidth, 0.0f)))
            {
                m_terrainEditorState.buildTool = tool;
            }

            if (selected)
            {
                ImGui::PopStyleColor(3);
            }
        };

        drawToolButton(TerrainBuildTool::Sculpt);
        ImGui::SameLine();
        drawToolButton(TerrainBuildTool::Smooth);
        ImGui::SameLine();
        drawToolButton(TerrainBuildTool::Flatten);
        ImGui::SameLine();
        drawToolButton(TerrainBuildTool::Noise);
        EndInspectorSection();
    }

    if (BeginInspectorSection({"TerrainBuildBrush", "Brush", nullptr, nullptr, true}))
    {
        DrawBrushSettings();
        EndInspectorSection();
    }

    if (BeginInspectorSection({"TerrainBuildToolSettings", "Tool Settings", nullptr, nullptr, true}))
    {
        switch (m_terrainEditorState.buildTool)
        {
            case TerrainBuildTool::Sculpt:
            {
                if (BeginPropertyGrid("SculptGrid"))
                {
                    DrawPropertyRowLabel("Direction");
                    if (ImGui::BeginCombo("##Direction", GetTerrainSculptDirectionLabel(m_terrainEditorState.sculptDirection)))
                    {
                        for (u32 i = 0; i < 2u; ++i)
                        {
                            const TerrainSculptDirection direction = static_cast<TerrainSculptDirection>(i);
                            const bool selected = (m_terrainEditorState.sculptDirection == direction);
                            if (ImGui::Selectable(GetTerrainSculptDirectionLabel(direction), selected))
                            {
                                m_terrainEditorState.sculptDirection = direction;
                            }
                            if (selected)
                            {
                                ImGui::SetItemDefaultFocus();
                            }
                        }
                        ImGui::EndCombo();
                    }
                    DrawPropertyCheckbox("Invert Shortcut", &m_terrainEditorState.useInvertShortcut);
                    EndPropertyGrid();
                }
                break;
            }
            case TerrainBuildTool::Smooth:
            {
                if (BeginPropertyGrid("SmoothGrid"))
                {
                    DrawPropertyDragInt("Iterations", &m_terrainEditorState.smoothIterations, 1.0f, 1, 100);
                    EndPropertyGrid();
                }
                m_terrainEditorState.smoothIterations = std::max(m_terrainEditorState.smoothIterations, 1);
                break;
            }
            case TerrainBuildTool::Flatten:
            {
                if (BeginPropertyGrid("FlattenGrid"))
                {
                    DrawPropertyRowLabel("Flatten Source");
                    if (ImGui::BeginCombo("##FlattenSource", GetTerrainFlattenTargetModeLabel(m_terrainEditorState.flattenTargetMode)))
                    {
                        for (u32 i = 0; i < 2u; ++i)
                        {
                            const TerrainFlattenTargetMode mode = static_cast<TerrainFlattenTargetMode>(i);
                            const bool selected = (m_terrainEditorState.flattenTargetMode == mode);
                            if (ImGui::Selectable(GetTerrainFlattenTargetModeLabel(mode), selected))
                            {
                                m_terrainEditorState.flattenTargetMode = mode;
                            }
                            if (selected)
                            {
                                ImGui::SetItemDefaultFocus();
                            }
                        }
                        ImGui::EndCombo();
                    }
                    if (m_terrainEditorState.flattenTargetMode == TerrainFlattenTargetMode::TargetHeight)
                    {
                        DrawPropertyDragFloat("Target Height", &m_terrainEditorState.flattenTargetHeight, 0.1f, -100000.0f, 100000.0f, "%.2f");
                    }
                    DrawPropertyRowLabel("Mode");
                    if (ImGui::BeginCombo("##FlattenMode", GetTerrainFlattenModeLabel(m_terrainEditorState.flattenMode)))
                    {
                        for (u32 i = 0; i < 3u; ++i)
                        {
                            const TerrainFlattenMode mode = static_cast<TerrainFlattenMode>(i);
                            const bool selected = (m_terrainEditorState.flattenMode == mode);
                            if (ImGui::Selectable(GetTerrainFlattenModeLabel(mode), selected))
                            {
                                m_terrainEditorState.flattenMode = mode;
                            }
                            if (selected)
                            {
                                ImGui::SetItemDefaultFocus();
                            }
                        }
                        ImGui::EndCombo();
                    }
                    EndPropertyGrid();
                }
                break;
            }
            case TerrainBuildTool::Noise:
            {
                if (BeginPropertyGrid("NoiseGrid"))
                {
                    DrawPropertyDragFloat("Noise Scale", &m_terrainEditorState.noiseScale, 0.25f, 0.01f, 100000.0f, "%.2f");
                    DrawPropertyDragFloat("Noise Strength", &m_terrainEditorState.noiseStrength, 0.25f, 0.0f, 100000.0f, "%.2f");
                    DrawPropertyRowLabel("Noise Mode");
                    if (ImGui::BeginCombo("##NoiseMode", GetTerrainNoiseModeLabel(m_terrainEditorState.noiseMode)))
                    {
                        for (u32 i = 0; i < 3u; ++i)
                        {
                            const TerrainNoiseMode mode = static_cast<TerrainNoiseMode>(i);
                            const bool selected = (m_terrainEditorState.noiseMode == mode);
                            if (ImGui::Selectable(GetTerrainNoiseModeLabel(mode), selected))
                            {
                                m_terrainEditorState.noiseMode = mode;
                            }
                            if (selected)
                            {
                                ImGui::SetItemDefaultFocus();
                            }
                        }
                        ImGui::EndCombo();
                    }
                    DrawPropertyDragInt("Seed", reinterpret_cast<int*>(&m_terrainEditorState.noiseSeed), 1.0f, 0, INT_MAX);
                    EndPropertyGrid();
                }
                break;
            }
            default:
                break;
        }
        EndInspectorSection();
    }

    if (BeginInspectorSection({"TerrainBuildPreview", "Preview", nullptr, nullptr, true}))
    {
        if (BeginPropertyGrid("PreviewGrid"))
        {
            DrawPropertyCheckbox("Show Chunk Bounds", &m_terrainEditorState.showChunkBoundsDebug);
            if (m_terrainEditorState.showChunkBoundsDebug)
            {
                DrawPropertyCheckbox("Color Bounds By LOD", &m_terrainEditorState.colorChunkBoundsByLodDebug);
            }
            DrawPropertyCheckbox("Show Hit Point", &m_terrainEditorState.showHitPointDebug);
            DrawPropertyCheckbox("Show Surface Normal", &m_terrainEditorState.showSurfaceNormalDebug);
            EndPropertyGrid();
        }

        if (m_terrainBrushPreview.visible && m_terrainBrushHitValid)
        {
            ImGui::Text("Hovered Sample: %u, %u", m_terrainBrushSampleX, m_terrainBrushSampleZ);
            ImGui::Text("Chunk: %u, %u", m_terrainBrushChunkX, m_terrainBrushChunkZ);
            ImGui::Text("Hit Distance: %.2f m", m_terrainBrushHitDistance);
            ImGui::Text("Brush preview follows the hovered terrain surface for the active %s tool.", GetTerrainBuildToolLabel(m_terrainEditorState.buildTool));
        }
        else
        {
            ImGui::Text("Hover the selected terrain in the viewport to preview the active brush.");
            ImGui::Text("Preview hides while right mouse look is active.");
        }

        ImGui::Text("Terrain interaction targets %u x %u height samples.", terrain.heightResolution, terrain.heightResolution);
        EndInspectorSection();
    }
}

void EditorApp::DrawTerrainPaintTab(Scene::TerrainComponent& terrain)
{
    Scene::EnsureTerrainSplatMaps(terrain);
    constexpr const char* kLayerChannelLabels[Scene::kMaxTerrainPaintLayers] = { "R", "G", "B", "A" };
    u32 activeLayerCount = 0u;
    for (bool used : terrain.paintLayerUsed)
    {
        activeLayerCount += used ? 1u : 0u;
    }
    u32 activeRenderChannelCount = 0u;
    for (u32 layerIndex = 0u; layerIndex < Scene::kMaxTerrainPaintLayers; ++layerIndex)
    {
        activeRenderChannelCount += Scene::IsTerrainRenderChannelUsed(terrain, layerIndex) ? 1u : 0u;
    }

    if (terrain.selectedPaintLayer < 0
        || static_cast<u32>(terrain.selectedPaintLayer) >= Scene::kMaxTerrainPaintLayers
        || !terrain.paintLayerUsed[static_cast<usize>(terrain.selectedPaintLayer)])
    {
        int firstUsedLayer = -1;
        for (u32 layerIndex = 0; layerIndex < Scene::kMaxTerrainPaintLayers; ++layerIndex)
        {
            if (terrain.paintLayerUsed[layerIndex])
            {
                firstUsedLayer = static_cast<int>(layerIndex);
                break;
            }
        }

        Scene::SelectTerrainPaintLayer(terrain, firstUsedLayer);
    }

    bool changed = false;

    if (m_ctx != nullptr && m_ctx->renderer != nullptr)
    {
        m_terrainPreviewRenderer.Configure(m_ctx->renderer, m_assetDatabase, m_cachedProjectRootStr.c_str());
    }

    constexpr double kAutoPlacementRebuildDebounceSeconds = 0.2;
    if (m_terrainEditorState.autoPlacementRebuildPending
        && !ImGui::IsAnyItemActive()
        && (ImGui::GetTime() - m_terrainEditorState.autoPlacementLastEditTime) >= kAutoPlacementRebuildDebounceSeconds)
    {
        Scene::MarkTerrainAutoLayerWeightsDirty(terrain);
        m_terrainEditorState.autoPlacementRebuildPending = false;
        terrain.effectiveWeightStats.autoPlacementRebuildPending = false;
    }

    if (BeginInspectorSection({"TerrainPaintBrush", "Brush", nullptr, nullptr, true}))
    {
        if (BeginPropertyGrid("TerrainPaintBrushGrid", 96.0f))
        {
            float brushSize = m_terrainEditorState.brushSize;
            if (DrawPropertySliderFloat("Size", &brushSize, 0.1f, 100000.0f, "%.1f"))
            {
                m_terrainEditorState.brushSize = brushSize;
            }
            m_terrainEditorState.brushSize = std::max(m_terrainEditorState.brushSize, 0.1f);

            static_cast<void>(DrawPropertySliderFloat("Strength", &m_terrainEditorState.brushStrength, 0.0f, 1.0f, "%.2f"));
            m_terrainEditorState.brushStrength = std::clamp(m_terrainEditorState.brushStrength, 0.0f, 1.0f);

            DrawPropertyRowLabel("Falloff");
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::BeginCombo("##TerrainBrushFalloff", GetTerrainBrushFalloffLabel(m_terrainEditorState.brushFalloff)))
            {
                for (u32 i = 0; i < 3u; ++i)
                {
                    const TerrainBrushFalloff falloff = static_cast<TerrainBrushFalloff>(i);
                    const bool selected = (m_terrainEditorState.brushFalloff == falloff);
                    if (ImGui::Selectable(GetTerrainBrushFalloffLabel(falloff), selected))
                    {
                        m_terrainEditorState.brushFalloff = falloff;
                    }
                    if (selected)
                    {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }
            EndPropertyGrid();
        }

        ImGui::Spacing();
        ImGui::Text("Brush Shape");
        for (u32 i = 0; i < 3u; ++i)
        {
            const TerrainBrushShape shape = static_cast<TerrainBrushShape>(i);
            const bool selected = (m_terrainEditorState.brushShape == shape);
            if (i > 0u)
            {
                ImGui::SameLine();
            }
            if (DrawPresetChip(GetTerrainBrushShapeLabel(shape), selected))
            {
                m_terrainEditorState.brushShape = shape;
            }
        }

        if (terrain.selectedPaintLayer >= 0
            && static_cast<u32>(terrain.selectedPaintLayer) < Scene::kMaxTerrainPaintLayers
            && terrain.paintLayerUsed[static_cast<usize>(terrain.selectedPaintLayer)])
        {
            const Scene::TerrainMaterialLayer& selectedLayer = terrain.paintLayers[static_cast<usize>(terrain.selectedPaintLayer)];
            ImGui::Text(
                "Painting: %s",
                selectedLayer.type == Scene::TerrainLayerType::ManualPaint ? selectedLayer.name.c_str() : "Manual layer required");
        }
        else
        {
            ImGui::TextDisabled("Painting: None");
        }
        EndInspectorSection();
    }

    const int selectedLayerIndex = terrain.selectedPaintLayer;
    const bool hasSelectedLayer = selectedLayerIndex >= 0
        && static_cast<u32>(selectedLayerIndex) < Scene::kMaxTerrainPaintLayers
        && terrain.paintLayerUsed[static_cast<usize>(selectedLayerIndex)];
    const bool selectedIsAutoPlacement = hasSelectedLayer
        && terrain.paintLayers[static_cast<usize>(selectedLayerIndex)].type == Scene::TerrainLayerType::AutoPlacement;

    if (BeginInspectorSection({"TerrainPaintActiveLayer", "Active Layer", nullptr, nullptr, true}))
    {
        if (hasSelectedLayer)
        {
            Scene::TerrainMaterialLayer& layer = terrain.paintLayers[static_cast<usize>(selectedLayerIndex)];
            char materialName[128] = {};
            static_cast<void>(GetTerrainAssetDisplayName(m_assetDatabase, layer.material, materialName, sizeof(materialName)));
            void* previewTexture = (layer.material.IsValid() && m_terrainPreviewRenderer.IsConfigured())
                ? m_terrainPreviewRenderer.GetMaterialPreviewTexture(layer.material, 96u)
                : nullptr;

            ImGui::BeginGroup();
            DrawTerrainMaterialPreview(previewTexture, layer.material, ImVec2(82.0f, 82.0f));
            ImGui::EndGroup();
            ImGui::SameLine();
            ImGui::BeginGroup();
            ImGui::TextUnformatted(layer.name.c_str());
            ImGui::Text("%s", selectedIsAutoPlacement ? "Auto Placement Layer" : materialName);
            ImGui::TextColored(
                ImVec4(0.32f, 0.82f, 0.45f, 1.0f),
                selectedIsAutoPlacement ? "Generated material rule set" : "Currently painting this layer");
            changed |= ImGui::Checkbox("Visible", &layer.visible);
            ImGui::SameLine();
            changed |= ImGui::Checkbox("Locked", &layer.locked);
            ImGui::EndGroup();

            if (BeginPropertyGrid("TerrainPaintActiveLayerGrid", 118.0f))
            {
                char nameBuffer[128] = {};
                std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", layer.name.c_str());
                DrawPropertyRowLabel("Name");
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::InputText("##LayerName", nameBuffer, sizeof(nameBuffer)))
                {
                    layer.name = nameBuffer[0] != '\0' ? nameBuffer : "Layer";
                    if (selectedIsAutoPlacement)
                    {
                        layer.autoPlacement.name = layer.name;
                    }
                    changed = true;
                }

                changed |= DrawPropertyDragFloat("Tiling", &layer.tiling, 0.05f, 0.001f, 10000.0f, "%.2f");
                if (!selectedIsAutoPlacement)
                {
                    changed |= DrawPropertySliderFloat("Normal Strength", &layer.normalStrength, 0.0f, 4.0f, "%.2f");
                    changed |= DrawPropertySliderFloat("Roughness", &layer.roughness, 0.0f, 1.0f, "%.2f");
                    changed |= DrawPropertySliderFloat("Metallic", &layer.metallic, 0.0f, 1.0f, "%.2f");
                }
                EndPropertyGrid();
            }

            if (!selectedIsAutoPlacement)
            {
                char materialPopupId[64] = {};
                std::snprintf(materialPopupId, sizeof(materialPopupId), "PickTerrainPaintMaterial%d", selectedLayerIndex);
                changed |= DrawTerrainAssetPicker("Material", materialPopupId, m_assetDatabase, Asset::GenaAssetType::Material, layer.material);
            }
            layer.tiling = std::max(layer.tiling, 0.001f);
            layer.normalStrength = std::max(layer.normalStrength, 0.0f);
            layer.roughness = std::clamp(layer.roughness, 0.0f, 1.0f);
            layer.metallic = std::clamp(layer.metallic, 0.0f, 1.0f);

            const u32 debugChannel = std::min(layer.channelIndex, Scene::kMaxTerrainPaintLayers - 1u);
            ImGui::Text("Blend Channel: Weight %s | Weightmap %u", kLayerChannelLabels[debugChannel], layer.weightmapIndex);
        }
        else
        {
            ImGui::TextDisabled("No paint layer selected.");
        }
        EndInspectorSection();
    }

    if (BeginInspectorSection({"TerrainPaintAutoPlacement", "Auto Placement Layer", nullptr, nullptr, selectedIsAutoPlacement}))
    {
        if (selectedIsAutoPlacement)
        {
            Scene::TerrainMaterialLayer& layer = terrain.paintLayers[static_cast<usize>(selectedLayerIndex)];
            Scene::TerrainAutoPlacementLayer& autoLayer = layer.autoPlacement;
            bool autoChanged = false;

            autoChanged |= ImGui::Checkbox("Enabled", &autoLayer.enabled);
            ImGui::SameLine();
            autoChanged |= ImGui::Checkbox("Normalize Slot Weights", &autoLayer.normalizeSlotWeights);

            if (BeginPropertyGrid("TerrainPaintAutoPlacementGrid", 144.0f))
            {
                autoChanged |= DrawPropertyDragFloat("Noise Scale", &autoLayer.noiseScale, 0.001f, 0.0f, 100.0f, "%.4f");
                autoChanged |= DrawPropertySliderFloat("Noise Strength", &autoLayer.noiseStrength, 0.0f, 1.0f, "%.2f");
                autoChanged |= DrawPropertyDragFloat("Blend Softness", &autoLayer.globalBlendSoftness, 0.01f, 0.05f, 8.0f, "%.2f");

                DrawPropertyRowLabel("Manual Mode");
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::BeginCombo("##TerrainAutoPaintMode", GetTerrainAutoPaintModeLabel(autoLayer.manualInteractionMode)))
                {
                    for (u32 modeIndex = 0u; modeIndex <= static_cast<u32>(Scene::TerrainAutoPaintMode::AutoWithPaintExclusion); ++modeIndex)
                    {
                        const Scene::TerrainAutoPaintMode mode = static_cast<Scene::TerrainAutoPaintMode>(modeIndex);
                        const bool selected = autoLayer.manualInteractionMode == mode;
                        if (ImGui::Selectable(GetTerrainAutoPaintModeLabel(mode), selected))
                        {
                            autoLayer.manualInteractionMode = mode;
                            autoChanged = true;
                        }
                        if (selected)
                        {
                            ImGui::SetItemDefaultFocus();
                        }
                    }
                    ImGui::EndCombo();
                }
                EndPropertyGrid();
            }

            autoLayer.noiseScale = std::max(autoLayer.noiseScale, 0.0f);
            autoLayer.noiseStrength = std::clamp(autoLayer.noiseStrength, 0.0f, 1.0f);
            autoLayer.globalBlendSoftness = std::max(autoLayer.globalBlendSoftness, 0.05f);

            if (autoLayer.slots.empty())
            {
                Scene::InitializeDefaultTerrainAutoPlacementLayer(layer);
                autoChanged = true;
            }

            if (ImGui::TreeNodeEx("Materials", ImGuiTreeNodeFlags_DefaultOpen))
            {
                for (u32 slotIndex = 0u; slotIndex < static_cast<u32>(autoLayer.slots.size()); ++slotIndex)
                {
                    Scene::TerrainAutoPlacementMaterialSlot& slot = autoLayer.slots[slotIndex];
                    ImGui::PushID(static_cast<int>(slotIndex));
                    char popupId[64] = {};
                    std::snprintf(popupId, sizeof(popupId), "PickTerrainAutoSlotMaterial%u", slotIndex);
                    autoChanged |= DrawTerrainAssetPicker(slot.name.c_str(), popupId, m_assetDatabase, Asset::GenaAssetType::Material, slot.material);
                    if (!slot.material.IsValid())
                    {
                        ImGui::TextColored(ImVec4(0.95f, 0.67f, 0.28f, 1.0f), "%s is empty", slot.name.c_str());
                    }
                    ImGui::PopID();
                }
                ImGui::TreePop();
            }

            if (ImGui::TreeNodeEx("Height Rules", ImGuiTreeNodeFlags_DefaultOpen))
            {
                for (u32 slotIndex = 0u; slotIndex < static_cast<u32>(autoLayer.slots.size()); ++slotIndex)
                {
                    Scene::TerrainAutoPlacementMaterialSlot& slot = autoLayer.slots[slotIndex];
                    ImGui::PushID(static_cast<int>(slotIndex));
                    ImGui::Text("%s", slot.name.c_str());
                    autoChanged |= ImGui::DragFloat("Min Height", &slot.minHeight, 0.5f, -100000.0f, 100000.0f, "%.2f");
                    autoChanged |= ImGui::DragFloat("Max Height", &slot.maxHeight, 0.5f, -100000.0f, 100000.0f, "%.2f");
                    autoChanged |= ImGui::DragFloat("Height Blend", &slot.heightBlendRange, 0.1f, 0.0f, 100000.0f, "%.2f");
                    slot.maxHeight = std::max(slot.maxHeight, slot.minHeight);
                    slot.heightBlendRange = std::max(slot.heightBlendRange, 0.0f);
                    ImGui::PopID();
                }
                ImGui::TreePop();
            }

            if (ImGui::TreeNodeEx("Slope Rules", ImGuiTreeNodeFlags_DefaultOpen))
            {
                for (u32 slotIndex = 0u; slotIndex < static_cast<u32>(autoLayer.slots.size()); ++slotIndex)
                {
                    Scene::TerrainAutoPlacementMaterialSlot& slot = autoLayer.slots[slotIndex];
                    ImGui::PushID(static_cast<int>(slotIndex));
                    ImGui::Text("%s", slot.name.c_str());
                    autoChanged |= ImGui::SliderFloat("Min Slope", &slot.minSlopeDegrees, 0.0f, 90.0f, "%.1f");
                    autoChanged |= ImGui::SliderFloat("Max Slope", &slot.maxSlopeDegrees, 0.0f, 90.0f, "%.1f");
                    autoChanged |= ImGui::DragFloat("Slope Blend", &slot.slopeBlendRange, 0.1f, 0.0f, 90.0f, "%.2f");
                    autoChanged |= ImGui::SliderFloat("Weight", &slot.weight, 0.0f, 1.0f, "%.2f");
                    slot.minSlopeDegrees = std::clamp(slot.minSlopeDegrees, 0.0f, 90.0f);
                    slot.maxSlopeDegrees = std::clamp(slot.maxSlopeDegrees, slot.minSlopeDegrees, 90.0f);
                    slot.slopeBlendRange = std::clamp(slot.slopeBlendRange, 0.0f, 90.0f);
                    slot.weight = std::clamp(slot.weight, 0.0f, 1.0f);
                    ImGui::PopID();
                }
                ImGui::TreePop();
            }

            if (autoChanged)
            {
                terrain.effectiveWeightStats.autoPlacementRebuildPending = true;
                m_terrainEditorState.autoPlacementRebuildPending = true;
                m_terrainEditorState.autoPlacementLastEditTime = ImGui::GetTime();
                changed = true;
            }

            if (m_terrainEditorState.autoPlacementRebuildPending)
            {
                ImGui::Text("Auto placement update pending...");
                if (!ImGui::IsAnyItemActive()
                    && (ImGui::GetTime() - m_terrainEditorState.autoPlacementLastEditTime) >= kAutoPlacementRebuildDebounceSeconds)
                {
                    Scene::MarkTerrainAutoLayerWeightsDirty(terrain);
                    m_terrainEditorState.autoPlacementRebuildPending = false;
                    terrain.effectiveWeightStats.autoPlacementRebuildPending = false;
                }
            }
        }
        else
        {
                ImGui::Text("Select an Auto Placement layer to edit generated material rules.");
        }
        EndInspectorSection();
    }

    static char s_newLayerName[128] = "Layer";
    static Asset::AssetID s_newMaterial = Asset::AssetID::Invalid();

    if (BeginInspectorSection({"TerrainPaintLayers", "Layers", nullptr, nullptr, true}))
    {
        ImGui::Text("%u / %u render channels used", activeRenderChannelCount, Scene::kMaxTerrainPaintLayers);

        if (ImGui::BeginChild("TerrainPaintLayersScroll", ImVec2(0.0f, 250.0f), false))
        {
            bool removedLayer = false;
            for (u32 layerIndex = 0; layerIndex < Scene::kMaxTerrainPaintLayers; ++layerIndex)
            {
                const bool slotUsed = terrain.paintLayerUsed[layerIndex];
                const bool renderChannelUsed = Scene::IsTerrainRenderChannelUsed(terrain, layerIndex);
                Scene::TerrainMaterialLayer& layer = terrain.paintLayers[layerIndex];
                const bool selected = terrain.selectedPaintLayer == static_cast<int>(layerIndex);

                ImGui::PushID(static_cast<int>(layerIndex));
                if (selected)
                {
                    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.12f, 0.18f, 0.26f, 1.0f));
                    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.22f, 0.48f, 0.84f, 1.0f));
                }
                else
                {
                    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.115f, 0.120f, 0.130f, 1.0f));
                    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.20f, 0.21f, 0.23f, 1.0f));
                }

                if (ImGui::BeginChild("LayerRow", ImVec2(0.0f, 64.0f), true, ImGuiWindowFlags_NoScrollbar))
                {
                    char materialName[128] = {};
                    const Asset::AssetID renderMaterial = Scene::ResolveTerrainRenderLayerMaterial(terrain, layerIndex);
                    static_cast<void>(GetTerrainAssetDisplayName(m_assetDatabase, renderMaterial, materialName, sizeof(materialName)));
                    void* previewTexture = (renderChannelUsed && renderMaterial.IsValid() && m_terrainPreviewRenderer.IsConfigured())
                        ? m_terrainPreviewRenderer.GetMaterialPreviewTexture(renderMaterial, 64u)
                        : nullptr;

                    DrawTerrainMaterialPreview(previewTexture, renderMaterial, ImVec2(44.0f, 44.0f));
                    ImGui::SameLine();
                    ImGui::BeginGroup();
                    ImGui::Text("%s", slotUsed ? layer.name.c_str() : (renderChannelUsed ? "Auto Material Slot" : "Empty Slot"));
                    ImGui::Text("%s", renderChannelUsed ? materialName : "No material assigned");
                    if (renderChannelUsed)
                    {
                        ImGui::Text("%s %u | Channel %s | Weightmap %u",
                                            slotUsed && layer.type == Scene::TerrainLayerType::AutoPlacement ? "Auto Layer" : "Slot",
                                            layerIndex + 1u,
                                            kLayerChannelLabels[layerIndex],
                                            0u);
                    }
                    else
                    {
                        ImGui::Text("Slot %u | Channel --", layerIndex + 1u);
                    }
                    ImGui::EndGroup();

                    const float controlsX = ImGui::GetWindowContentRegionMax().x - 220.0f;
                    if (controlsX > ImGui::GetCursorPosX())
                    {
                        ImGui::SameLine(controlsX);
                    }
                    if (!slotUsed)
                    {
                        ImGui::BeginDisabled();
                    }
                    if (ImGui::Checkbox("V", &layer.visible))
                    {
                        changed = true;
                    }
                    ImGui::SameLine();
                    if (ImGui::Checkbox("L", &layer.locked))
                    {
                        changed = true;
                    }
                    if (!slotUsed)
                    {
                        ImGui::EndDisabled();
                    }

                    ImGui::SameLine();
                    const float buttonWidth = 64.0f;
                    if (!slotUsed)
                    {
                        ImGui::BeginDisabled();
                    }
                    if (ImGui::Button(selected ? "Selected" : "Select", ImVec2(buttonWidth, 0.0f)))
                    {
                        Scene::SelectTerrainPaintLayer(terrain, static_cast<int>(layerIndex));
                        changed = true;
                    }
                    if (!slotUsed)
                    {
                        ImGui::EndDisabled();
                    }
                    ImGui::SameLine();

                    const bool canRemove = slotUsed
                        && !(layer.type == Scene::TerrainLayerType::ManualPaint && layerIndex == 0u && activeLayerCount > 1u);
                    if (!canRemove)
                    {
                        ImGui::BeginDisabled();
                    }
                    if (ImGui::Button("Remove", ImVec2(buttonWidth, 0.0f)))
                    {
                        if (Scene::RemoveTerrainPaintLayer(terrain, layerIndex))
                        {
                            changed = true;
                            removedLayer = true;
                            if (activeLayerCount > 0u)
                            {
                                --activeLayerCount;
                            }
                        }
                    }
                    if (!canRemove)
                    {
                        ImGui::EndDisabled();
                    }
                }
                ImGui::EndChild();

                ImGui::PopStyleColor(2);
                ImGui::PopID();

                if (removedLayer)
                {
                    break;
                }
            }
        }
        ImGui::EndChild();
        EndInspectorSection();
    }

    if (BeginInspectorSection({"TerrainPaintAddLayer", "Add Layer", nullptr, nullptr, true}))
    {
        ImGui::InputText("Layer Name", s_newLayerName, sizeof(s_newLayerName));
        static_cast<void>(DrawTerrainAssetPicker("Material", "PickTerrainAddPaintMaterial", m_assetDatabase, Asset::GenaAssetType::Material, s_newMaterial));

        const bool canAddLayer = activeRenderChannelCount < Scene::kMaxTerrainPaintLayers && terrain.splatMapResolution > 0u;
        if (!canAddLayer)
        {
            ImGui::BeginDisabled();
        }
        if (ImGui::Button("+ Manual Paint Layer##TerrainPaintAddLayerButton", ImVec2(-1.0f, 0.0f)))
        {
            Scene::TerrainMaterialLayer layer{};
            layer.name = s_newLayerName[0] != '\0' ? s_newLayerName : "Layer";
            layer.material = s_newMaterial;

            if (Scene::AddTerrainPaintLayer(terrain, layer))
            {
                std::snprintf(s_newLayerName, sizeof(s_newLayerName), "Layer");
                s_newMaterial = Asset::AssetID::Invalid();
                changed = true;
            }
        }
        if (ImGui::Button("+ Auto Placement Layer##TerrainPaintAddAutoLayerButton", ImVec2(-1.0f, 0.0f)))
        {
            Scene::TerrainMaterialLayer autoPaintLayer{};
            Scene::InitializeDefaultTerrainAutoPlacementLayer(autoPaintLayer);
            autoPaintLayer.name = "MountainAuto";
            autoPaintLayer.autoPlacement.name = autoPaintLayer.name;

            if (Scene::AddTerrainAutoPlacementLayer(terrain, autoPaintLayer.autoPlacement))
            {
                changed = true;
            }
            else
            {
                ImGui::OpenPopup("TerrainAutoLayerAddFailed");
            }
        }
        if (ImGui::BeginPopup("TerrainAutoLayerAddFailed"))
        {
            ImGui::Text("Auto Placement needs three contiguous free terrain channels for Bottom/Middle/Top.");
            ImGui::EndPopup();
        }
        if (!canAddLayer)
        {
            ImGui::EndDisabled();
            ImGui::Text("Terrain paint supports up to %u layers.", Scene::kMaxTerrainPaintLayers);
        }
        EndInspectorSection();
    }

    if (BeginInspectorSection({"TerrainPaintDebug", "Debug", nullptr, nullptr, false}))
    {
        bool selectedLockedOrHidden = false;
        if (hasSelectedLayer)
        {
            const Scene::TerrainMaterialLayer& selectedLayer = terrain.paintLayers[static_cast<usize>(selectedLayerIndex)];
            selectedLockedOrHidden = selectedLayer.locked || !selectedLayer.visible;
            const u32 debugChannel = std::min(selectedLayer.channelIndex, Scene::kMaxTerrainPaintLayers - 1u);
            ImGui::Text("Selected Layer Channel: %s", kLayerChannelLabels[debugChannel]);
            ImGui::Text("Selected Layer Mapping: weightmap=%u channel=%u",
                        selectedLayer.weightmapIndex,
                        selectedLayer.channelIndex);
        }
        else
        {
            ImGui::TextDisabled("Selected Layer Channel: None");
        }

        if (m_terrainBrushHitValid)
        {
            ImGui::Text("Brush Hit Sample: %u, %u", m_terrainBrushSampleX, m_terrainBrushSampleZ);
        }
        else
        {
            ImGui::TextDisabled("Brush Hit Sample: none");
        }

        bool weightmapDirty = false;
        if (!terrain.weightmaps.empty())
        {
            weightmapDirty = terrain.weightmaps[0].dirty;
        }
        ImGui::Text("Weightmap[0] Dirty: %s", weightmapDirty ? "true" : "false");
        ImGui::Text("Selected Layer Locked/Hidden: %s", selectedLockedOrHidden ? "true" : "false");
        ImGui::Text("Auto Placement Rebuild Pending: %s", terrain.effectiveWeightStats.autoPlacementRebuildPending ? "true" : "false");
        ImGui::Text("Auto Placement Rebuild Time: %.3f ms", terrain.effectiveWeightStats.autoPlacementRebuildTimeMs);
        ImGui::Text("Effective Weight Dirty Regions: %u", terrain.effectiveWeightStats.effectiveWeightDirtyRegions);
        ImGui::Text("Effective Weight Pixels Updated: %u", terrain.effectiveWeightStats.effectiveWeightPixelsUpdated);
        ImGui::Text("Effective Weight Full Rebuild Count: %u", terrain.effectiveWeightStats.effectiveWeightFullRebuildCount);
        ImGui::Text("Effective Weight Partial Rebuild Count: %u", terrain.effectiveWeightStats.effectiveWeightPartialRebuildCount);
        ImGui::Text("Grass Chunks Dirtied By Weight Change: %u", terrain.effectiveWeightStats.grassChunksDirtiedByWeightChange);
        ImGui::Text("Auto Placement Worker Busy: %s", terrain.effectiveWeightStats.autoPlacementWorkerBusy ? "true" : "false");

        static bool s_showSelectedLayerWeightPreview = false;
        static int s_selectedLayerWeightPreviewMode = 5;
        constexpr const char* kPreviewModeLabels[] =
        {
            "Auto Height Mask",
            "Auto Slope Mask",
            "Auto Noise Mask",
            "Auto Layer Weight",
            "Manual Layer Weight",
            "Final Effective Layer Weight",
            "Manual WeightMap Channel",
            "Auto WeightMap Channel",
            "Manual Override Mask"
        };
        ImGui::Checkbox("Preview Selected Layer Weightmap", &s_showSelectedLayerWeightPreview);
        if (s_showSelectedLayerWeightPreview)
        {
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::BeginCombo("Preview Mode", kPreviewModeLabels[std::clamp(s_selectedLayerWeightPreviewMode, 0, 8)]))
            {
                for (int modeIndex = 0; modeIndex < 9; ++modeIndex)
                {
                    const bool selected = s_selectedLayerWeightPreviewMode == modeIndex;
                    if (ImGui::Selectable(kPreviewModeLabels[modeIndex], selected))
                    {
                        s_selectedLayerWeightPreviewMode = modeIndex;
                    }
                    if (selected)
                    {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }
        }
        if (s_showSelectedLayerWeightPreview && hasSelectedLayer && !terrain.weightmaps.empty())
        {
            Scene::RegenerateTerrainEffectiveWeightmaps(terrain);
            const Scene::TerrainWeightmap* previewWeightmap = nullptr;
            if ((s_selectedLayerWeightPreviewMode == 5) && !terrain.effectiveWeightmaps.empty())
            {
                previewWeightmap = &terrain.effectiveWeightmaps[0];
            }
            else if ((s_selectedLayerWeightPreviewMode == 7) && !terrain.autoWeightmaps.empty())
            {
                previewWeightmap = &terrain.autoWeightmaps[0];
            }
            else if ((s_selectedLayerWeightPreviewMode == 8) && !terrain.manualOverrideWeightmaps.empty())
            {
                previewWeightmap = &terrain.manualOverrideWeightmaps[0];
            }
            else
            {
                previewWeightmap = &terrain.weightmaps[0];
            }

            const Scene::TerrainWeightmap& weightmap = *previewWeightmap;
            if (!weightmap.weights.empty() && weightmap.resolution > 0u)
            {
                constexpr i32 kPreviewResolution = 48;
                const ImVec2 previewSize(168.0f, 168.0f);
                const ImVec2 topLeft = ImGui::GetCursorScreenPos();
                ImGui::InvisibleButton("SelectedLayerWeightPreview", previewSize);
                ImDrawList* drawList = ImGui::GetWindowDrawList();
                if (drawList != nullptr)
                {
                    const f32 cellWidth = previewSize.x / static_cast<f32>(kPreviewResolution);
                    const f32 cellHeight = previewSize.y / static_cast<f32>(kPreviewResolution);
                    const u32 channel = terrain.paintLayers[static_cast<usize>(selectedLayerIndex)].channelIndex;
                    auto readChannel = [](const glm::vec4& pixel, u32 channelIndex)
                    {
                        switch (channelIndex)
                        {
                            case 0u: return pixel.x;
                            case 1u: return pixel.y;
                            case 2u: return pixel.z;
                            default: return pixel.w;
                        }
                    };

                    for (i32 previewZ = 0; previewZ < kPreviewResolution; ++previewZ)
                    {
                        for (i32 previewX = 0; previewX < kPreviewResolution; ++previewX)
                        {
                            const u32 srcX = (kPreviewResolution > 1)
                                ? static_cast<u32>(std::lround(
                                    static_cast<f32>(previewX) * static_cast<f32>(weightmap.resolution - 1u)
                                    / static_cast<f32>(kPreviewResolution - 1)))
                                : 0u;
                            const u32 srcZ = (kPreviewResolution > 1)
                                ? static_cast<u32>(std::lround(
                                    static_cast<f32>(previewZ) * static_cast<f32>(weightmap.resolution - 1u)
                                    / static_cast<f32>(kPreviewResolution - 1)))
                                : 0u;
                            const usize srcIndex = static_cast<usize>(srcZ) * static_cast<usize>(weightmap.resolution)
                                + static_cast<usize>(srcX);
                            if (srcIndex >= weightmap.weights.size())
                            {
                                continue;
                            }

                            f32 value = 0.0f;
                            const f32 u = (weightmap.resolution > 1u)
                                ? static_cast<f32>(srcX) / static_cast<f32>(weightmap.resolution - 1u)
                                : 0.0f;
                            const f32 v = (weightmap.resolution > 1u)
                                ? static_cast<f32>(srcZ) / static_cast<f32>(weightmap.resolution - 1u)
                                : 0.0f;
                            if (s_selectedLayerWeightPreviewMode >= 0 && s_selectedLayerWeightPreviewMode <= 3)
                            {
                                const Scene::TerrainAutoLayerMaskValues masks = Scene::EvaluateTerrainAutoLayerMasksAtUv(
                                    terrain,
                                    static_cast<u32>(selectedLayerIndex),
                                    u,
                                    v);
                                if (s_selectedLayerWeightPreviewMode == 0)
                                {
                                    value = masks.heightMask;
                                }
                                else if (s_selectedLayerWeightPreviewMode == 1)
                                {
                                    value = masks.slopeMask;
                                }
                                else if (s_selectedLayerWeightPreviewMode == 2)
                                {
                                    value = masks.noiseMask;
                                }
                                else
                                {
                                    value = masks.autoWeight;
                                }
                            }
                            else if (s_selectedLayerWeightPreviewMode == 4)
                            {
                                value = Scene::SampleTerrainLayerWeight(
                                    terrain,
                                    static_cast<u32>(selectedLayerIndex),
                                    u,
                                    v,
                                    false);
                            }
                            else if (s_selectedLayerWeightPreviewMode == 8)
                            {
                                value = std::clamp(readChannel(weightmap.weights[srcIndex], 0u), 0.0f, 1.0f);
                            }
                            else
                            {
                                value = std::clamp(readChannel(weightmap.weights[srcIndex], channel), 0.0f, 1.0f);
                            }
                            const ImU32 color = ImGui::GetColorU32(ImVec4(value, value, value, 1.0f));
                            const ImVec2 cellMin(
                                topLeft.x + static_cast<f32>(previewX) * cellWidth,
                                topLeft.y + static_cast<f32>(previewZ) * cellHeight);
                            const ImVec2 cellMax(cellMin.x + cellWidth + 1.0f, cellMin.y + cellHeight + 1.0f);
                            drawList->AddRectFilled(cellMin, cellMax, color);
                        }
                    }

                    drawList->AddRect(topLeft, ImVec2(topLeft.x + previewSize.x, topLeft.y + previewSize.y), IM_COL32(255, 255, 255, 255));
                }
            }
            else
            {
                ImGui::TextDisabled("Weightmap preview unavailable.");
            }
        }
        EndInspectorSection();
    }

    if (changed)
    {
        Scene::EnsureTerrainSplatMaps(terrain);
        if (m_state.selectedEntity.IsValid())
        {
            SyncTerrainEntityPresentation(m_state.selectedEntity);
        }
        m_state.sceneDirty = true;
    }
}

void EditorApp::DrawTerrainManageTab(Scene::TerrainComponent& terrain)
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr || !m_state.selectedEntity.IsValid())
    {
        ImGui::TextDisabled("Terrain management is unavailable without an active selection.");
        return;
    }

    ECS::Registry& registry = *m_ctx->registry;
    const ECS::Entity terrainEntity = m_state.selectedEntity;
    Scene::MeshComponent* mesh = registry.TryGetComponent<Scene::MeshComponent>(terrainEntity);
    if (mesh == nullptr)
    {
        ImGui::TextDisabled("Selected terrain is missing its mesh component.");
        return;
    }

    bool changed = false;

    if (BeginInspectorSection({"TerrainManageGeneral", "General", nullptr, nullptr, true}))
    {
        ImGui::Text("Terrain Type");
        ImGui::TextUnformatted(GetTerrainTypeLabel(terrain.type));
        ImGui::Spacing();

        const bool materialChanged = DrawTerrainMaterialAssetPicker(m_assetDatabase, terrain.material);
        if (materialChanged)
        {
            terrain.SetMaterial(terrain.material);
            changed = true;
        }

        if (BeginPropertyGrid("GeneralGrid"))
        {
            f32 width = terrain.width;
            f32 length = terrain.length;
            f32 maxHeight = terrain.maxHeight;
            const bool dimensionsChanged =
                DrawPropertyDragFloat("Width", &width, 1.0f, 1.0f, 100000.0f, "%.1f")
                | DrawPropertyDragFloat("Length", &length, 1.0f, 1.0f, 100000.0f, "%.1f")
                | DrawPropertyDragFloat("Max Height", &maxHeight, 1.0f, 1.0f, 100000.0f, "%.1f");
            if (dimensionsChanged)
            {
                terrain.SetDimensions(width, length, maxHeight);
                changed = true;
            }
            EndPropertyGrid();
        }
        EndInspectorSection();
    }

    if (BeginInspectorSection({"TerrainManageResolution", "Resolution", nullptr, nullptr, true}))
    {
        if (BeginPropertyGrid("ResolutionGrid"))
        {
            int heightResolution = static_cast<int>(terrain.heightResolution);
            int detailResolution = static_cast<int>(terrain.detailResolution);
            const bool heightResolutionChanged = DrawPropertyDragInt("Height Res.", &heightResolution, 1.0f, 2, 8192);
            const bool detailResolutionChanged = DrawPropertyDragInt("Detail Res.", &detailResolution, 1.0f, 1, 8192);
            int chunkResolution = static_cast<int>(terrain.chunkResolution);
            const bool chunkResolutionChanged = DrawPropertyDragInt("Chunk Res.", &chunkResolution, 1.0f, 2, 1024);
            heightResolution = std::max(heightResolution, 2);
            detailResolution = std::max(detailResolution, 1);
            chunkResolution = std::max(chunkResolution, 2);

            if (heightResolutionChanged)
            {
                terrain.SetHeightResolution(static_cast<u32>(heightResolution));
                changed = true;
            }
            if (detailResolutionChanged)
            {
                terrain.SetDetailResolution(static_cast<u32>(detailResolution));
                changed = true;
            }
            if (chunkResolutionChanged)
            {
                terrain.SetChunkResolution(static_cast<u32>(chunkResolution));
                changed = true;
            }
            EndPropertyGrid();
        }

        if (ImGui::Button("Chunk Preset: 129 (Performance)"))
        {
            terrain.SetChunkResolution(129u);
            changed = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Chunk Preset: 64 (High Edit Detail)"))
        {
            terrain.SetChunkResolution(64u);
            changed = true;
        }

        ImGui::Text("Height Samples: %u", terrain.GetSampleCount());
        EndInspectorSection();
    }

    if (BeginInspectorSection({"TerrainManageLOD", "LOD", nullptr, nullptr, true}))
    {
        bool skirtSettingsChanged = false;

        if (BeginPropertyGrid("LODGrid"))
        {
            bool enableLOD = terrain.enableLOD;
            if (DrawPropertyCheckbox("Enable LOD", &enableLOD))
            {
                terrain.enableLOD = enableLOD;
                changed = true;
            }

            f32 lod1Distance = terrain.lodDistances[1];
            f32 lod2Distance = terrain.lodDistances[2];
            f32 lod3Distance = terrain.lodDistances[3];
            const bool lodDistanceChanged =
                DrawPropertyDragFloat("LOD 1 Distance", &lod1Distance, 1.0f, 1.0f, 100000.0f, "%.1f")
                | DrawPropertyDragFloat("LOD 2 Distance", &lod2Distance, 1.0f, 1.0f, 100000.0f, "%.1f")
                | DrawPropertyDragFloat("LOD 3 Distance", &lod3Distance, 1.0f, 1.0f, 100000.0f, "%.1f");
            if (lodDistanceChanged)
            {
                terrain.lodDistances[0] = 0.0f;
                terrain.lodDistances[1] = std::max(lod1Distance, terrain.lodDistances[0]);
                terrain.lodDistances[2] = std::max(lod2Distance, terrain.lodDistances[1]);
                terrain.lodDistances[3] = std::max(lod3Distance, terrain.lodDistances[2]);
                terrain.lodDistance = terrain.lodDistances[1];
                changed = true;
            }

            f32 lodHysteresis = terrain.lodHysteresis;
            if (DrawPropertyDragFloat("LOD Hysteresis", &lodHysteresis, 0.25f, 0.0f, 5000.0f, "%.2f"))
            {
                terrain.lodHysteresis = std::max(lodHysteresis, 0.0f);
                changed = true;
            }

            f32 maxRenderDistance = terrain.maxRenderDistance;
            if (DrawPropertyDragFloat("Max Render Distance", &maxRenderDistance, 5.0f, 50.0f, 100000.0f, "%.1f"))
            {
                terrain.maxRenderDistance = std::max(maxRenderDistance, 50.0f);
                changed = true;
            }

            bool useLodSkirts = terrain.useLODSkirts;
            if (DrawPropertyCheckbox("Use LOD Skirts", &useLodSkirts))
            {
                terrain.useLODSkirts = useLodSkirts;
                skirtSettingsChanged = true;
                changed = true;
            }

            f32 skirtDepth = terrain.skirtDepth;
            if (DrawPropertyDragFloat("Skirt Depth", &skirtDepth, 0.25f, 0.0f, 10000.0f, "%.2f"))
            {
                terrain.skirtDepth = std::max(skirtDepth, 0.0f);
                skirtSettingsChanged = true;
                changed = true;
            }
            EndPropertyGrid();
        }

        if (ImGui::Button("Apply Aggressive LOD Preset"))
        {
            terrain.lodDistances = { 0.0f, 80.0f, 180.0f, 350.0f };
            terrain.lodDistance = terrain.lodDistances[1];
            changed = true;
        }

        std::array<u32, Scene::TerrainComponent::MaxLODLevels> chunkLodCounts = { 0u, 0u, 0u, 0u };
        for (const Scene::TerrainChunk& chunk : terrain.chunks)
        {
            const u32 clampedLod = std::min(chunk.currentLOD, Scene::TerrainComponent::MaxLODLevels - 1u);
            ++chunkLodCounts[clampedLod];
        }
        ImGui::Text(
            "Chunk LOD usage: LOD0=%u LOD1=%u LOD2=%u LOD3=%u",
            chunkLodCounts[0],
            chunkLodCounts[1],
            chunkLodCounts[2],
            chunkLodCounts[3]);

        if (m_terrainBrushHitValid)
        {
            const auto findHoveredChunk = [this, &terrain]() -> const Scene::TerrainChunk*
            {
                for (const Scene::TerrainChunk& chunk : terrain.chunks)
                {
                    if (chunk.chunkX == m_terrainBrushChunkX && chunk.chunkZ == m_terrainBrushChunkZ)
                    {
                        return &chunk;
                    }
                }
                return nullptr;
            };

            if (const Scene::TerrainChunk* hoveredChunk = findHoveredChunk())
            {
                ImGui::Text(
                    "Hovered Chunk LOD: (%u, %u) current=%u target=%u",
                    hoveredChunk->chunkX,
                    hoveredChunk->chunkZ,
                    hoveredChunk->currentLOD,
                    hoveredChunk->targetLOD);
            }
        }

        if (skirtSettingsChanged)
        {
            Scene::MarkAllChunksDirty(terrain);
        }
        EndInspectorSection();
    }

    if (BeginInspectorSection({"TerrainManageHeightmap", "Heightmap", nullptr, nullptr, true}))
    {
        if (BeginPropertyGrid("HeightmapGrid"))
        {
            DrawPropertyCheckbox("Flip X", &m_terrainEditorState.heightmapFlipX);
            DrawPropertyCheckbox("Flip Z", &m_terrainEditorState.heightmapFlipZ);
            DrawPropertyCheckbox("Invert", &m_terrainEditorState.heightmapInvert);
            DrawPropertyCheckbox("Normalize Import", &m_terrainEditorState.heightmapImportNormalize);
            DrawPropertyCheckbox("Normalize Export", &m_terrainEditorState.heightmapExportNormalize);
            DrawPropertyDragFloat("Import Height Scale", &m_terrainEditorState.heightmapImportScale, 0.01f, 0.0f, 1000.0f, "%.3f");
            DrawPropertyDragFloat("Import Height Offset", &m_terrainEditorState.heightmapImportOffset, 0.01f, -1000.0f, 1000.0f, "%.3f");
            EndPropertyGrid();
        }

        if (ImGui::Button("Import Heightmap", ImVec2(-1.0f, 0.0f)))
        {
            std::vector<std::string> selectedPaths;
            if (OpenNativeOpenFileDialog(
                    "Import Terrain Heightmap",
                    "Heightmap Files|*.png;*.jpg;*.jpeg;*.bmp;*.tga|Image Files|*.png;*.jpg;*.jpeg;*.bmp;*.tga|All Files|*.*|",
                    false,
                    selectedPaths)
                && !selectedPaths.empty())
            {
                CancelTerrainBrushStroke();
                Scene::TerrainHeightmapImportSettings importSettings{};
                importSettings.filePath = selectedPaths.front();
                importSettings.resizeToTerrainResolution = true;
                importSettings.flipX = m_terrainEditorState.heightmapFlipX;
                importSettings.flipZ = m_terrainEditorState.heightmapFlipZ;
                importSettings.invert = m_terrainEditorState.heightmapInvert;
                importSettings.heightScale = m_terrainEditorState.heightmapImportScale;
                importSettings.heightOffset = m_terrainEditorState.heightmapImportOffset;
                importSettings.normalize = m_terrainEditorState.heightmapImportNormalize;
                if (Scene::ImportTerrainHeightmap(terrain, importSettings))
                {
                    m_state.sceneDirty = true;
                }
            }
        }

        if (ImGui::Button("Export Heightmap", ImVec2(-1.0f, 0.0f)))
        {
            std::string exportPath;
            if (OpenNativeSaveFileDialog(
                    "Export Terrain Heightmap",
                    "PNG Image|*.png|All Files|*.*|",
                    "png",
                    exportPath))
            {
                Scene::TerrainHeightmapExportSettings exportSettings{};
                exportSettings.filePath = exportPath;
                exportSettings.normalize = m_terrainEditorState.heightmapExportNormalize;
                exportSettings.invert = m_terrainEditorState.heightmapInvert;
                exportSettings.flipX = m_terrainEditorState.heightmapFlipX;
                exportSettings.flipZ = m_terrainEditorState.heightmapFlipZ;
                static_cast<void>(Scene::ExportTerrainHeightmap(terrain, exportSettings));
            }
        }
        EndInspectorSection();
    }

    if (BeginInspectorSection({"TerrainManageNoiseHeightmap", "Noise Heightmap", nullptr, nullptr, true}))
    {
        static_cast<void>(DrawTerrainNoiseSettingsControls(
            m_terrainEditorState.heightmapNoiseSettings,
            "ManageNoiseHeightmap"));

        if (ImGui::Button("Generate Noise Heightmap", ImVec2(-1.0f, 0.0f)))
        {
            CancelTerrainBrushStroke();
            Scene::GenerateNoiseHeightmap(terrain, m_terrainEditorState.heightmapNoiseSettings);
            m_state.sceneDirty = true;
        }
        ImGui::Text("Generation runs only when applied; chunk rebuilds stay budgeted by Auto Rebuild.");
        EndInspectorSection();
    }

    if (BeginInspectorSection({"TerrainManageActions", "Actions", nullptr, nullptr, true}))
    {
        if (BeginPropertyGrid("ActionsGrid"))
        {
            bool autoRebuild = terrain.autoRebuild;
            if (DrawPropertyCheckbox("Auto Rebuild", &autoRebuild))
            {
                terrain.autoRebuild = autoRebuild;
                changed = true;
            }
            EndPropertyGrid();
        }

        if (ImGui::Button("Rebuild Terrain", ImVec2(-1.0f, 0.0f)))
        {
            SyncTerrainEntityPresentation(terrainEntity);
            if (m_ctx->assetRegistry != nullptr && m_ctx->systemAllocator != nullptr)
            {
                Scene::TerrainSystem terrainSystem(m_ctx->assetRegistry, m_ctx->systemAllocator);
                if (terrainSystem.RebuildTerrainMesh(terrain))
                {
                    s_meshViewCache.clear();
                    ViewportPanel::ClearMeshViewCache();
                    if (m_ctx->renderer != nullptr)
                    {
                        for (const Scene::TerrainChunk& chunk : terrain.chunks)
                        {
                            for (u32 lodIndex = 0u; lodIndex < Scene::TerrainComponent::MaxLODLevels; ++lodIndex)
                            {
                                if (chunk.lodMeshes[lodIndex].IsValid())
                                {
                                    m_ctx->renderer->InvalidateBindlessMeshResident(BuildMeshKey(chunk.lodMeshes[lodIndex]));
                                }
                            }
                        }
                    }
                }
            }
            m_state.sceneDirty = true;
        }
        if (ImGui::Button("Reset Terrain", ImVec2(-1.0f, 0.0f)))
        {
            GEN_LOG_INFO(kLogCategory, "[Terrain] Reset Terrain is not implemented yet.");
        }
        EndInspectorSection();
    }

    if (changed)
    {
        SyncTerrainEntityPresentation(terrainEntity);
        m_state.sceneDirty = true;
    }
}

void EditorApp::DrawBrushSettings()
{
    if (BeginPropertyGrid("BrushSettingsGrid"))
    {
        DrawPropertyDragFloat("Brush Size", &m_terrainEditorState.brushSize, 0.25f, 0.1f, 100000.0f, "%.2f");
        m_terrainEditorState.brushSize = std::max(m_terrainEditorState.brushSize, 0.1f);
        DrawPropertySliderFloat("Brush Strength", &m_terrainEditorState.brushStrength, 0.0f, 1.0f, "%.2f");

        DrawPropertyRowLabel("Brush Type");
        if (ImGui::BeginCombo("##BrushType", GetTerrainBrushShapeLabel(m_terrainEditorState.brushShape)))
        {
            for (u32 i = 0; i < 3u; ++i)
            {
                const TerrainBrushShape shape = static_cast<TerrainBrushShape>(i);
                const bool selected = (m_terrainEditorState.brushShape == shape);
                if (ImGui::Selectable(GetTerrainBrushShapeLabel(shape), selected))
                {
                    m_terrainEditorState.brushShape = shape;
                }
                if (selected)
                {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }

        DrawPropertyRowLabel("Brush Falloff");
        if (ImGui::BeginCombo("##BrushFalloff", GetTerrainBrushFalloffLabel(m_terrainEditorState.brushFalloff)))
        {
            for (u32 i = 0; i < 3u; ++i)
            {
                const TerrainBrushFalloff falloff = static_cast<TerrainBrushFalloff>(i);
                const bool selected = (m_terrainEditorState.brushFalloff == falloff);
                if (ImGui::Selectable(GetTerrainBrushFalloffLabel(falloff), selected))
                {
                    m_terrainEditorState.brushFalloff = falloff;
                }
                if (selected)
                {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }

        EndPropertyGrid();
    }

    if (m_terrainEditorState.brushShape == TerrainBrushShape::AlphaTexture)
    {
        ImGui::Text("Alpha texture brush masks are reserved for a future terrain painting pass.");
    }
}

void EditorApp::DrawCreateNewTerrainUI()
{
    TerrainCreationState& state = m_terrainCreationState;

    if (ImGui::CollapsingHeader("General", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::Text("Terrain Type");
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::BeginCombo("##TerrainType", GetTerrainTypeLabel(state.terrainType)))
        {
            for (u32 typeIndex = 0; typeIndex < 4u; ++typeIndex)
            {
                const Scene::TerrainType type = static_cast<Scene::TerrainType>(typeIndex);
                const bool selected = (state.terrainType == type);
                if (ImGui::Selectable(GetTerrainTypeLabel(type), selected))
                {
                    state.terrainType = type;
                }
                if (selected)
                {
                    ImGui::SetItemDefaultFocus();
                }
                if (ImGui::IsItemHovered())
                {
                    ImGui::BeginTooltip();
                    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24.0f);
                    ImGui::TextUnformatted(GetTerrainTypeDescription(type));
                    ImGui::PopTextWrapPos();
                    ImGui::EndTooltip();
                }
            }
            ImGui::EndCombo();
        }
        ImGui::TextWrapped("%s", GetTerrainTypeDescription(state.terrainType));

        ImGui::Spacing();
        ImGui::Text("Terrain Dimensions");
        ImGui::DragFloat("Width (m)", &state.width, 1.0f, 1.0f, 100000.0f, "%.1f");
        ImGui::DragFloat("Length (m)", &state.length, 1.0f, 1.0f, 100000.0f, "%.1f");

        ImGui::Spacing();
        ImGui::Text("Resolution");
        ImGui::InputInt("Height Resolution", &state.heightResolution);
        state.heightResolution = std::max(state.heightResolution, 2);
        ImGui::InputInt("Detail Resolution", &state.detailResolution);
        state.detailResolution = std::max(state.detailResolution, 1);

        ImGui::Spacing();
        ImGui::Text("Type-Specific Settings");
        switch (state.terrainType)
        {
            case Scene::TerrainType::Static:
                ImGui::DragFloat("Max Height", &state.maxHeight, 1.0f, 1.0f, 100000.0f, "%.1f");
                ImGui::DragFloat("LOD Distance", &state.lodDistance, 1.0f, 1.0f, 100000.0f, "%.1f");
                ImGui::InputInt("Chunk Resolution", &state.chunkResolution);
                state.chunkResolution = std::max(state.chunkResolution, 2);
                if (ImGui::Button("Use 129 Chunk Preset"))
                {
                    state.chunkResolution = 129;
                }
                ImGui::SameLine();
                if (ImGui::Button("Use 64 Chunk Preset"))
                {
                    state.chunkResolution = 64;
                }
                break;
            case Scene::TerrainType::Infinite:
                ImGui::DragFloat("Chunk Size", &state.chunkSize, 1.0f, 1.0f, 100000.0f, "%.1f");
                ImGui::DragFloat("View Distance", &state.viewDistance, 1.0f, 1.0f, 100000.0f, "%.1f");
                ImGui::InputInt("LOD Levels", &state.lodLevels);
                state.lodLevels = std::max(state.lodLevels, 1);
                break;
            case Scene::TerrainType::Voxel:
                ImGui::DragFloat("Voxel Size", &state.voxelSize, 0.05f, 0.01f, 1000.0f, "%.2f");
                ImGui::InputInt("Chunk Resolution", &state.chunkResolution);
                state.chunkResolution = std::max(state.chunkResolution, 1);
                break;
            case Scene::TerrainType::VoxelInfinite:
                ImGui::DragFloat("Voxel Size", &state.voxelSize, 0.05f, 0.01f, 1000.0f, "%.2f");
                ImGui::InputInt("Chunk Resolution", &state.chunkResolution);
                state.chunkResolution = std::max(state.chunkResolution, 1);
                ImGui::DragFloat("View Distance", &state.viewDistance, 1.0f, 1.0f, 100000.0f, "%.1f");
                ImGui::DragFloat("Streaming Radius", &state.streamingRadius, 1.0f, 1.0f, 100000.0f, "%.1f");
                break;
            default:
                break;
        }
    }

    if (ImGui::CollapsingHeader("Transform", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::DragFloat3("Position", &state.position.x, 0.1f, -100000.0f, 100000.0f, "%.2f");
        ImGui::DragFloat3("Rotation", &state.rotation.x, 0.25f, -360.0f, 360.0f, "%.2f deg");
        ImGui::DragFloat3("Scale", &state.scale.x, 0.01f, -1000.0f, 1000.0f, "%.2f");
    }

    if (ImGui::CollapsingHeader("Base Heightmap", ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (ImGui::BeginCombo("Base Heightmap Mode", GetTerrainBaseHeightModeLabel(state.baseHeightMode)))
        {
            for (u32 i = 0; i < 2u; ++i)
            {
                const Scene::TerrainBaseHeightMode mode = static_cast<Scene::TerrainBaseHeightMode>(i);
                const bool selected = (state.baseHeightMode == mode);
                if (ImGui::Selectable(GetTerrainBaseHeightModeLabel(mode), selected))
                {
                    state.baseHeightMode = mode;
                }
                if (selected)
                {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }

        if (state.baseHeightMode == Scene::TerrainBaseHeightMode::Noise)
        {
            static_cast<void>(DrawTerrainNoiseSettingsControls(state.noiseSettings, "CreateBaseNoise"));
        }
    }

    if (ImGui::CollapsingHeader("Material", ImGuiTreeNodeFlags_DefaultOpen))
    {
        static_cast<void>(DrawTerrainMaterialAssetPicker(m_assetDatabase, state.material));
    }

    if (ImGui::CollapsingHeader("Preview", ImGuiTreeNodeFlags_DefaultOpen))
    {
        DrawTerrainPreview();
    }

    const bool canCreate = IsTerrainCreationStateValid();
    if (!canCreate)
    {
        ImGui::Text("Enter positive dimensions and type-specific settings to enable terrain creation.");
    }

    ImGui::Spacing();
    ImGui::BeginDisabled(!canCreate);
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.55f, 0.25f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.18f, 0.63f, 0.29f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.11f, 0.49f, 0.22f, 1.0f));
    if (ImGui::Button("Create Terrain", ImVec2(-1.0f, 0.0f)))
    {
        CreateTerrainFromState(state);
    }
    ImGui::PopStyleColor(3);
    ImGui::EndDisabled();
}

void EditorApp::DrawImportTerrainUI()
{
    TerrainCreationState& state = m_terrainCreationState;
    state.terrainType = Scene::TerrainType::Static;

    if (ImGui::CollapsingHeader("General", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::Text("Import Source");
        char heightmapPath[1024] = {};
        std::snprintf(heightmapPath, sizeof(heightmapPath), "%s", state.heightmapPath.c_str());
        if (ImGui::InputText("Heightmap File", heightmapPath, sizeof(heightmapPath)))
        {
            state.heightmapPath = heightmapPath;
        }

        if (ImGui::Button("Browse Heightmap...", ImVec2(-1.0f, 0.0f)))
        {
            std::vector<std::string> selectedPaths;
            if (OpenNativeOpenFileDialog(
                    "Select Heightmap",
                    "Heightmap Files|*.png;*.jpg;*.jpeg;*.bmp;*.tga|Image Files|*.png;*.jpg;*.jpeg;*.bmp;*.tga|All Files|*.*|",
                    false,
                    selectedPaths)
                && !selectedPaths.empty())
            {
                state.heightmapPath = selectedPaths.front();
            }
        }
        ImGui::Text("Supported formats: PNG, JPG, BMP, TGA");

        ImGui::Spacing();
        ImGui::Text("Import Settings");
        ImGui::DragFloat("Width", &state.width, 1.0f, 1.0f, 100000.0f, "%.1f");
        ImGui::DragFloat("Length", &state.length, 1.0f, 1.0f, 100000.0f, "%.1f");
        ImGui::DragFloat("Max Height", &state.maxHeight, 1.0f, 1.0f, 100000.0f, "%.1f");
        ImGui::InputInt("Height Resolution", &state.heightResolution);
        state.heightResolution = std::max(state.heightResolution, 2);
        ImGui::InputInt("Detail Resolution", &state.detailResolution);
        state.detailResolution = std::max(state.detailResolution, 1);
        ImGui::InputInt("Chunk Resolution", &state.chunkResolution);
        state.chunkResolution = std::max(state.chunkResolution, 2);
        if (ImGui::Button("Use 129 Chunk Preset"))
        {
            state.chunkResolution = 129;
        }
        ImGui::SameLine();
        if (ImGui::Button("Use 64 Chunk Preset"))
        {
            state.chunkResolution = 64;
        }
        ImGui::Checkbox("Flip X", &state.flipX);
        ImGui::Checkbox("Flip Z", &state.flipZ);
        ImGui::Checkbox("Invert", &state.invertHeightmap);
        ImGui::Checkbox("Normalize", &state.normalizeHeightmap);
        ImGui::DragFloat("Height Scale", &state.importHeightScale, 0.01f, 0.0f, 1000.0f, "%.3f");
        ImGui::DragFloat("Height Offset", &state.importHeightOffset, 0.01f, -1000.0f, 1000.0f, "%.3f");
    }

    if (ImGui::CollapsingHeader("Material", ImGuiTreeNodeFlags_DefaultOpen))
    {
        static_cast<void>(DrawTerrainMaterialAssetPicker(m_assetDatabase, state.material));
    }

    if (ImGui::CollapsingHeader("Preview", ImGuiTreeNodeFlags_DefaultOpen))
    {
        DrawTerrainPreview();
    }

    const bool canImport = IsTerrainImportStateValid();
    if (!canImport)
    {
        ImGui::Text("Select a supported heightmap and enter positive dimensions to enable import.");
    }

    ImGui::Spacing();
    ImGui::BeginDisabled(!canImport);
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.43f, 0.69f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.20f, 0.50f, 0.78f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.13f, 0.38f, 0.61f, 1.0f));
    if (ImGui::Button("Import Terrain", ImVec2(-1.0f, 0.0f)))
    {
        CreateTerrainFromState(state);
    }
    ImGui::PopStyleColor(3);
    ImGui::EndDisabled();
}

void EditorApp::DrawTerrainPreview()
{
    const TerrainCreationState& state = m_terrainCreationState;
    char dimensionLabel[128] = {};
    std::snprintf(dimensionLabel, sizeof(dimensionLabel), "%.0fm x %.0fm", state.width, state.length);
    ImGui::TextWrapped("Viewport preview is active while the Terrain tool is selected.");
    ImGui::Text("Footprint: %s", dimensionLabel);
    ImGui::Text("Origin: terrain corner aligns to the entity transform origin.");
    if (state.mode == TerrainCreationState::Mode::ImportData)
    {
        ImGui::Text(state.heightmapPath.empty()
            ? "Heightmap preview placeholder shown as viewport bounds."
            : "Selected heightmap uses viewport bounds placeholder preview.");
    }
    else
    {
        ImGui::Text("Static terrain preview is drawn in the viewport as a placeholder plane.");
    }
}

void EditorApp::RenderTerrainBrushPreview(const TerrainBrushPreview& preview)
{
    if (m_ctx == nullptr || m_ctx->renderer == nullptr || !preview.visible)
    {
        return;
    }

    Render::Renderer& renderer = *m_ctx->renderer;
    const Vec3 previewNormal = preview.normal.NormalizedSafe();
    if (previewNormal.LengthSquared() <= kEpsilon * kEpsilon)
    {
        return;
    }

    const Quat previewRotation = BuildRotationFromUpToNormal(previewNormal);
    const Vec3 previewPosition = preview.position + previewNormal * 0.03f;
    const f32 outerRadius = std::max(preview.radius, 0.1f);
    const f32 innerRadius = std::max(preview.radius * (0.45f + 0.35f * std::clamp(preview.strength, 0.0f, 1.0f)), 0.05f);
    const bool terrainPaintActive = m_activeToolbarTool == EditorToolbarTool::Terrain
        && m_terrainEditorState.activeTab == TerrainEditorState::Tab::Paint;
    const Vec3 outerColor = terrainPaintActive ? Vec3(0.28f, 0.92f, 0.48f) : Vec3(0.98f, 0.84f, 0.30f);
    const Vec3 innerColor = terrainPaintActive ? Vec3(0.72f, 0.98f, 0.78f) : Vec3(0.38f, 0.92f, 0.55f);

    renderer.SubmitEditorWireDraw(Render::EditorWireDrawDesc{
        .primitive = Render::EditorWirePrimitive::TerrainBrush,
        .transform = Mat4x4::TRS(previewPosition, previewRotation, Vec3(outerRadius, 1.0f, outerRadius)),
        .color = outerColor,
    });

    renderer.SubmitEditorWireDraw(Render::EditorWireDrawDesc{
        .primitive = Render::EditorWirePrimitive::TerrainBrush,
        .transform = Mat4x4::TRS(previewPosition + previewNormal * 0.01f, previewRotation, Vec3(innerRadius, 1.0f, innerRadius)),
        .color = innerColor,
    });

    renderer.SubmitEditorWireDraw(Render::EditorWireDrawDesc{
        .primitive = Render::EditorWirePrimitive::Sphere,
        .transform = Mat4x4::TRS(previewPosition + previewNormal * 0.015f, Quat::Identity(), Vec3(std::max(outerRadius * 0.05f, 0.05f))),
        .color = Vec3(0.96f, 0.96f, 0.98f),
    });
}

void EditorApp::DrawTerrainBrushHud()
{
    if (m_ctx == nullptr
        || m_ctx->registry == nullptr
        || !PanelVisible(PanelId::Terrain)
        || m_activeToolbarTool != EditorToolbarTool::Terrain
        || m_terrainEditorState.activeTab != TerrainEditorState::Tab::Paint
        || !m_terrainBrushPreview.visible
        || !m_terrainBrushHitValid
        || !m_state.selectedEntity.IsValid())
    {
        return;
    }

    const Scene::TerrainComponent* terrain = m_ctx->registry->TryGetComponent<Scene::TerrainComponent>(m_state.selectedEntity);
    if (terrain == nullptr
        || terrain->selectedPaintLayer < 0
        || static_cast<u32>(terrain->selectedPaintLayer) >= Scene::kMaxTerrainPaintLayers
        || !terrain->paintLayerUsed[static_cast<usize>(terrain->selectedPaintLayer)])
    {
        return;
    }

    const Scene::TerrainMaterialLayer& layer = terrain->paintLayers[static_cast<usize>(terrain->selectedPaintLayer)];
    const float viewportX = m_state.viewportScreenX;
    const float viewportY = m_state.viewportScreenY;
    const float viewportW = std::max(m_state.viewportWidth, 1.0f);
    const float viewportH = std::max(m_state.viewportHeight, 1.0f);

    ImVec2 pos = ImGui::GetMousePos();
    pos.x = std::clamp(pos.x + 22.0f, viewportX + 12.0f, viewportX + viewportW - 210.0f);
    pos.y = std::clamp(pos.y + 22.0f, viewportY + 52.0f, viewportY + viewportH - 124.0f);

    ImGui::SetNextWindowPos(pos, ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.86f);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration
        | ImGuiWindowFlags_NoDocking
        | ImGuiWindowFlags_AlwaysAutoResize
        | ImGuiWindowFlags_NoSavedSettings
        | ImGuiWindowFlags_NoFocusOnAppearing
        | ImGuiWindowFlags_NoNav
        | ImGuiWindowFlags_NoInputs;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 7.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 10.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.08f, 0.09f, 0.09f, 0.92f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.20f, 0.58f, 0.34f, 0.85f));
    if (ImGui::Begin("##TerrainBrushHud", nullptr, flags))
    {
        ImGui::TextColored(ImVec4(0.28f, 0.86f, 0.44f, 1.0f), "%s", layer.name.c_str());
        ImGui::Separator();
        ImGui::Text("Size");
        ImGui::SameLine(90.0f);
        ImGui::Text("%.1f", m_terrainEditorState.brushSize);
        ImGui::Text("Strength");
        ImGui::SameLine(90.0f);
        ImGui::Text("%.2f", std::clamp(m_terrainEditorState.brushStrength, 0.0f, 1.0f));
        ImGui::Text("Falloff");
        ImGui::SameLine(90.0f);
        ImGui::TextUnformatted(GetTerrainBrushFalloffLabel(m_terrainEditorState.brushFalloff));
    }
    ImGui::End();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
}

void EditorApp::BeginTerrainBrushStroke(ECS::Entity terrainEntity)
{
    if (!terrainEntity.IsValid())
    {
        CancelTerrainBrushStroke();
        return;
    }

    if (m_terrainBrushStrokeState.active && m_terrainBrushStrokeState.terrainEntity == terrainEntity)
    {
        return;
    }

    CancelTerrainBrushStroke();
    m_terrainBrushStrokeState.active = true;
    m_terrainBrushStrokeState.terrainEntity = terrainEntity;
    m_terrainBrushStrokeState.hasFlattenSampleHeight = false;
    m_terrainBrushStrokeState.flattenSampleHeight = 0.0f;
}

void EditorApp::RecordTerrainSampleBeforeEdit(Scene::TerrainComponent& terrain, u32 index, f32 currentHeight)
{
    if (!m_terrainBrushStrokeState.active || terrain.heightResolution == 0u)
    {
        return;
    }

    m_terrainBrushStrokeState.modifiedIndices.insert(index);
    const auto [_, inserted] = m_terrainBrushStrokeState.beforeHeights.emplace(index, currentHeight);
    if (!inserted)
    {
        return;
    }

    const u32 sampleX = index % terrain.heightResolution;
    const u32 sampleZ = index / terrain.heightResolution;
    m_terrainBrushStrokeState.minX = std::min(m_terrainBrushStrokeState.minX, sampleX);
    m_terrainBrushStrokeState.minZ = std::min(m_terrainBrushStrokeState.minZ, sampleZ);
    m_terrainBrushStrokeState.maxX = std::max(m_terrainBrushStrokeState.maxX, sampleX);
    m_terrainBrushStrokeState.maxZ = std::max(m_terrainBrushStrokeState.maxZ, sampleZ);
}

void EditorApp::EndTerrainBrushStroke()
{
    if (!m_terrainBrushStrokeState.active)
    {
        return;
    }

    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        CancelTerrainBrushStroke();
        return;
    }

    ECS::Registry& registry = *m_ctx->registry;
    const ECS::Entity terrainEntity = m_terrainBrushStrokeState.terrainEntity;
    if (!terrainEntity.IsValid() || !registry.IsAlive(terrainEntity))
    {
        CancelTerrainBrushStroke();
        return;
    }

    Scene::TerrainComponent* terrain = registry.TryGetComponent<Scene::TerrainComponent>(terrainEntity);
    if (terrain == nullptr || !terrain->IsValid() || m_terrainBrushStrokeState.beforeHeights.empty())
    {
        CancelTerrainBrushStroke();
        return;
    }

    auto* command = new TerrainHeightEditCommand{};
    command->registry = &registry;
    command->terrainEntity = terrainEntity;
    command->minX = std::numeric_limits<u32>::max();
    command->minZ = std::numeric_limits<u32>::max();

    std::vector<u32> sortedIndices{};
    sortedIndices.reserve(m_terrainBrushStrokeState.modifiedIndices.size());
    for (const u32 index : m_terrainBrushStrokeState.modifiedIndices)
    {
        sortedIndices.push_back(index);
    }
    std::sort(sortedIndices.begin(), sortedIndices.end());

    for (const u32 index : sortedIndices)
    {
        const auto beforeIt = m_terrainBrushStrokeState.beforeHeights.find(index);
        if (beforeIt == m_terrainBrushStrokeState.beforeHeights.end())
        {
            continue;
        }

        const usize sampleIndex = static_cast<usize>(index);
        if (sampleIndex >= terrain->heightData.size())
        {
            continue;
        }

        const f32 beforeHeight = beforeIt->second;
        const f32 afterHeight = terrain->heightData[sampleIndex];
        if (!TerrainHeightsDiffer(beforeHeight, afterHeight))
        {
            continue;
        }

        command->indices.push_back(index);
        command->beforeHeights.push_back(beforeHeight);
        command->afterHeights.push_back(afterHeight);

        const u32 sampleX = index % terrain->heightResolution;
        const u32 sampleZ = index / terrain->heightResolution;
        command->minX = std::min(command->minX, sampleX);
        command->minZ = std::min(command->minZ, sampleZ);
        command->maxX = std::max(command->maxX, sampleX);
        command->maxZ = std::max(command->maxZ, sampleZ);
    }

    CancelTerrainBrushStroke();

    if (command->indices.empty() || command->minX == std::numeric_limits<u32>::max())
    {
        delete command;
        return;
    }

    m_undoRedo.Execute(command);
    m_state.sceneDirty = true;
}

void EditorApp::CancelTerrainBrushStroke()
{
    m_terrainBrushStrokeState.active = false;
    m_terrainBrushStrokeState.terrainEntity = ECS::Entity::Invalid();
    m_terrainBrushStrokeState.beforeHeights.clear();
    m_terrainBrushStrokeState.modifiedIndices.clear();
    m_terrainBrushStrokeState.hasFlattenSampleHeight = false;
    m_terrainBrushStrokeState.flattenSampleHeight = 0.0f;
    m_terrainBrushStrokeState.minX = std::numeric_limits<u32>::max();
    m_terrainBrushStrokeState.minZ = std::numeric_limits<u32>::max();
    m_terrainBrushStrokeState.maxX = 0;
    m_terrainBrushStrokeState.maxZ = 0;
}

void EditorApp::RecordTerrainSampleBeforeEditCallback(void* userData,
                                                      Scene::TerrainComponent& terrain,
                                                      u32 index,
                                                      f32 currentHeight)
{
    if (userData == nullptr)
    {
        return;
    }

    static_cast<EditorApp*>(userData)->RecordTerrainSampleBeforeEdit(terrain, index, currentHeight);
}

void EditorApp::BeginTerrainPaintStroke(ECS::Entity terrainEntity)
{
    if (!terrainEntity.IsValid())
    {
        CancelTerrainPaintStroke();
        return;
    }

    if (m_terrainPaintStrokeState.active && m_terrainPaintStrokeState.terrainEntity == terrainEntity)
    {
        return;
    }

    CancelTerrainPaintStroke();
    m_terrainPaintStrokeState.active = true;
    m_terrainPaintStrokeState.terrainEntity = terrainEntity;
}

void EditorApp::RecordTerrainPaintPixelBeforeEdit(Scene::TerrainComponent& terrain,
                                                  u32 pixelIndex,
                                                  const glm::vec4& currentWeight)
{
    if (!m_terrainPaintStrokeState.active || terrain.weightmaps.empty())
    {
        return;
    }

    m_terrainPaintStrokeState.modifiedPixels.insert(pixelIndex);
    static_cast<void>(m_terrainPaintStrokeState.beforeWeights.emplace(pixelIndex, currentWeight));
}

void EditorApp::EndTerrainPaintStroke()
{
    if (!m_terrainPaintStrokeState.active)
    {
        return;
    }

    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        CancelTerrainPaintStroke();
        return;
    }

    ECS::Registry& registry = *m_ctx->registry;
    const ECS::Entity terrainEntity = m_terrainPaintStrokeState.terrainEntity;
    if (!terrainEntity.IsValid() || !registry.IsAlive(terrainEntity))
    {
        CancelTerrainPaintStroke();
        return;
    }

    Scene::TerrainComponent* terrain = registry.TryGetComponent<Scene::TerrainComponent>(terrainEntity);
    if (terrain == nullptr || terrain->weightmaps.empty() || m_terrainPaintStrokeState.beforeWeights.empty())
    {
        CancelTerrainPaintStroke();
        return;
    }

    const Scene::TerrainWeightmap& weightmap = terrain->weightmaps[0];
    if (weightmap.resolution == 0u || weightmap.weights.empty())
    {
        CancelTerrainPaintStroke();
        return;
    }

    auto* command = new TerrainPaintEditCommand{};
    command->registry = &registry;
    command->terrainEntity = terrainEntity;

    std::vector<u32> sortedPixels{};
    sortedPixels.reserve(m_terrainPaintStrokeState.modifiedPixels.size());
    for (const u32 pixelIndex : m_terrainPaintStrokeState.modifiedPixels)
    {
        sortedPixels.push_back(pixelIndex);
    }
    std::sort(sortedPixels.begin(), sortedPixels.end());

    for (const u32 pixelIndex : sortedPixels)
    {
        const auto beforeIt = m_terrainPaintStrokeState.beforeWeights.find(pixelIndex);
        if (beforeIt == m_terrainPaintStrokeState.beforeWeights.end())
        {
            continue;
        }

        const usize sampleIndex = static_cast<usize>(pixelIndex);
        if (sampleIndex >= weightmap.weights.size())
        {
            continue;
        }

        const glm::vec4 beforeWeight = beforeIt->second;
        const glm::vec4 afterWeight = weightmap.weights[sampleIndex];
        if (!TerrainPaintWeightsDiffer(beforeWeight, afterWeight))
        {
            continue;
        }

        command->pixelIndices.push_back(pixelIndex);
        command->beforeWeights.push_back(beforeWeight);
        command->afterWeights.push_back(afterWeight);
    }

    CancelTerrainPaintStroke();

    if (command->pixelIndices.empty())
    {
        delete command;
        return;
    }

    m_undoRedo.Execute(command);
    m_state.sceneDirty = true;
}

void EditorApp::CancelTerrainPaintStroke()
{
    m_terrainPaintStrokeState.active = false;
    m_terrainPaintStrokeState.terrainEntity = ECS::Entity::Invalid();
    m_terrainPaintStrokeState.beforeWeights.clear();
    m_terrainPaintStrokeState.modifiedPixels.clear();
}

void EditorApp::BeginFoliageStroke(ECS::Entity terrainEntity)
{
    if (!terrainEntity.IsValid())
    {
        CancelFoliageStroke();
        return;
    }

    if (m_foliageStrokeState.active && m_foliageStrokeState.terrainEntity == terrainEntity)
    {
        return;
    }

    CancelFoliageStroke();
    m_foliageStrokeState.active = true;
    m_foliageStrokeState.terrainEntity = terrainEntity;
    m_foliageStrokeState.strokeId = m_nextFoliageStrokeId++;
    if (m_nextFoliageStrokeId == 0ull)
    {
        m_nextFoliageStrokeId = 1ull;
    }

    if (m_ctx != nullptr && m_ctx->registry != nullptr && m_ctx->registry->IsAlive(terrainEntity))
    {
        if (auto* terrain = m_ctx->registry->TryGetComponent<Scene::TerrainComponent>(terrainEntity))
        {
            terrain->foliage.deferHismRebuilds = true;
        }
    }
}

void EditorApp::RecordFoliageInstanceAdded(const Scene::FoliageInstance& instance)
{
    if (!m_foliageStrokeState.active)
    {
        return;
    }

    m_foliageStrokeState.addedInstances.push_back(instance);
}

void EditorApp::RecordFoliageInstanceRemoved(const Scene::FoliageInstance& instance)
{
    if (!m_foliageStrokeState.active)
    {
        return;
    }

    m_foliageStrokeState.removedInstances.push_back(instance);
}

void EditorApp::EndFoliageStroke()
{
    if (!m_foliageStrokeState.active)
    {
        return;
    }

    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        CancelFoliageStroke();
        return;
    }

    ECS::Registry& registry = *m_ctx->registry;
    const ECS::Entity terrainEntity = m_foliageStrokeState.terrainEntity;
    if (!terrainEntity.IsValid() || !registry.IsAlive(terrainEntity))
    {
        CancelFoliageStroke();
        return;
    }

    Scene::TerrainComponent* terrain = registry.TryGetComponent<Scene::TerrainComponent>(terrainEntity);
    if (terrain == nullptr)
    {
        CancelFoliageStroke();
        return;
    }

    terrain->foliage.deferHismRebuilds = false;

    std::vector<Scene::FoliageInstance> added = m_foliageStrokeState.addedInstances;
    std::vector<Scene::FoliageInstance> removed = m_foliageStrokeState.removedInstances;

    for (auto removeIt = removed.begin(); removeIt != removed.end();)
    {
        auto addIt = std::find_if(
            added.begin(),
            added.end(),
            [&](const Scene::FoliageInstance& instance)
            {
                return FoliageIdentityMatches(instance, *removeIt);
            });
        if (addIt != added.end())
        {
            added.erase(addIt);
            removeIt = removed.erase(removeIt);
            continue;
        }

        ++removeIt;
    }

    CancelFoliageStroke();

    if (added.empty() && removed.empty())
    {
        return;
    }

    auto* command = new FoliageEditCommand{};
    command->registry = &registry;
    command->terrainEntity = terrainEntity;
    command->addedInstances = std::move(added);
    command->removedInstances = std::move(removed);

    m_undoRedo.Execute(command);
    m_state.sceneDirty = true;
}

void EditorApp::CancelFoliageStroke()
{
    if (m_ctx != nullptr
        && m_ctx->registry != nullptr
        && m_foliageStrokeState.terrainEntity.IsValid()
        && m_ctx->registry->IsAlive(m_foliageStrokeState.terrainEntity))
    {
        if (auto* terrain = m_ctx->registry->TryGetComponent<Scene::TerrainComponent>(m_foliageStrokeState.terrainEntity))
        {
            terrain->foliage.deferHismRebuilds = false;
        }
    }

    m_foliageStrokeState.active = false;
    m_foliageStrokeState.terrainEntity = ECS::Entity::Invalid();
    m_foliageStrokeState.strokeId = 0ull;
    m_foliageStrokeState.addedInstances.clear();
    m_foliageStrokeState.removedInstances.clear();
}

void EditorApp::RecordTerrainPaintPixelBeforeEditCallback(void* userData,
                                                          Scene::TerrainComponent& terrain,
                                                          u32 pixelIndex,
                                                          const glm::vec4& currentWeight)
{
    if (userData == nullptr)
    {
        return;
    }

    static_cast<EditorApp*>(userData)->RecordTerrainPaintPixelBeforeEdit(terrain, pixelIndex, currentWeight);
}

void EditorApp::RecordFoliageInstanceAddedCallback(void* userData,
                                                   const Scene::FoliageInstance& instance)
{
    if (userData == nullptr)
    {
        return;
    }

    static_cast<EditorApp*>(userData)->RecordFoliageInstanceAdded(instance);
}

void EditorApp::RecordFoliageInstanceRemovedCallback(void* userData,
                                                     const Scene::FoliageInstance& instance)
{
    if (userData == nullptr)
    {
        return;
    }

    static_cast<EditorApp*>(userData)->RecordFoliageInstanceRemoved(instance);
}

void EditorApp::SubmitTerrainPreviewVisualization(Render::Renderer& renderer, f32 deltaTime)
{
    m_terrainBrushPreview.visible = false;
    m_terrainBrushHitValid = false;
    m_terrainBrushHitDistance = 0.0f;

    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        CancelTerrainBrushStroke();
        return;
    }

    const Platform::Input& input = m_ctx->GetInput();
    if (input.IsMouseButtonReleased(Platform::MouseButton::Left) && m_terrainBrushStrokeState.active)
    {
        EndTerrainBrushStroke();
    }
    if (input.IsMouseButtonReleased(Platform::MouseButton::Left) && m_terrainPaintStrokeState.active)
    {
        EndTerrainPaintStroke();
    }
    if (input.IsMouseButtonReleased(Platform::MouseButton::Left) && m_foliageStrokeState.active)
    {
        EndFoliageStroke();
    }

    const bool terrainToolActive = PanelVisible(PanelId::Terrain) && (m_activeToolbarTool == EditorToolbarTool::Terrain);
    const bool foliageToolActive = PanelVisible(PanelId::Foliage) && (m_activeToolbarTool == EditorToolbarTool::Foliage);

    if (!(terrainToolActive || foliageToolActive)
        || m_state.mode != EditorMode::Edit)
    {
        CancelTerrainBrushStroke();
        CancelTerrainPaintStroke();
        CancelFoliageStroke();
        return;
    }

    if (!terrainToolActive)
    {
        CancelTerrainBrushStroke();
        CancelTerrainPaintStroke();
    }
    if (!foliageToolActive)
    {
        CancelFoliageStroke();
    }

    ECS::Registry& registry = *m_ctx->registry;
    const bool terrainEntitySelected = IsTerrainEntitySelected();
    const ECS::Entity foliageTerrainEntity = foliageToolActive
        ? ResolveFoliageTerrainEntity(registry, m_state.selectedEntity, m_lastTerrainEditorEntity)
        : ECS::Entity::Invalid();

    if (terrainEntitySelected || (foliageToolActive && foliageTerrainEntity.IsValid()))
    {
        const ECS::Entity activeTerrainEntity = terrainEntitySelected ? m_state.selectedEntity : foliageTerrainEntity;
        if (terrainToolActive
            && (!terrainEntitySelected
                || (m_terrainEditorState.activeTab != TerrainEditorState::Tab::Build
                    && m_terrainEditorState.activeTab != TerrainEditorState::Tab::Paint)))
        {
            CancelTerrainBrushStroke();
            CancelTerrainPaintStroke();
            CancelFoliageStroke();
            return;
        }

        if (!activeTerrainEntity.IsValid())
        {
            CancelTerrainBrushStroke();
            CancelTerrainPaintStroke();
            CancelFoliageStroke();
            return;
        }

        m_lastTerrainEditorEntity = activeTerrainEntity;

        Scene::TerrainComponent* terrain = terrainEntitySelected
            ? registry.TryGetComponent<Scene::TerrainComponent>(activeTerrainEntity)
            : TryGetFoliageOwnerComponent(registry, activeTerrainEntity);
        Scene::TransformComponent* transform = registry.TryGetComponent<Scene::TransformComponent>(activeTerrainEntity);
        if (terrain == nullptr || transform == nullptr)
        {
            CancelTerrainBrushStroke();
            CancelTerrainPaintStroke();
            CancelFoliageStroke();
            return;
        }

        const bool mouseCaptured = (m_ctx->platform != nullptr)
            && (m_ctx->platform->GetWindow().GetMouseCaptureMode() == Platform::Window::MouseCaptureMode::Captured);
        if (mouseCaptured || input.IsMouseButtonDown(Platform::MouseButton::Right) || !PanelVisible(PanelId::Viewport))
        {
            return;
        }

        // Brush edits are allowed only while the viewport window actively owns pointer interaction.
        const bool viewportOwnsMouseInput = m_state.viewportMouseOwned && m_state.viewportFocused;

        Ray terrainRay{};
        if (!BuildViewportPickRay(
                m_state,
                input,
                m_camera.GetCamera(),
                renderer.GetViewportWidth(),
                renderer.GetViewportHeight(),
                terrainRay))
        {
            return;
        }

        const Scene::TerrainRaycastHit terrainHit = Scene::RaycastTerrain(*terrain, transform->worldMatrix, terrainRay);
        const Scene::FoliageSurfaceHit foliageHit = foliageToolActive
            ? Scene::RaycastFoliageSurface(registry, terrainRay)
            : Scene::FoliageSurfaceHit{};

        if ((terrainToolActive && !terrainHit.hit)
            || (foliageToolActive && !foliageHit.hit))
        {
            return;
        }

        const Vec3 previewPosition = terrainToolActive
            ? terrainHit.worldPosition
            : Vec3(foliageHit.position);
        const Vec3 previewNormal = terrainToolActive
            ? terrainHit.normal
            : Vec3(foliageHit.normal);

        m_terrainBrushPreview.visible = true;
        m_terrainBrushPreview.position = previewPosition;
        m_terrainBrushPreview.normal = previewNormal;
        m_terrainBrushPreview.radius = terrainToolActive
            ? std::max(m_terrainEditorState.brushSize, 0.1f)
            : std::max(m_foliageEditorState.brushSize, 0.1f);
        m_terrainBrushPreview.strength = terrainToolActive
            ? std::clamp(m_terrainEditorState.brushStrength, 0.0f, 1.0f)
            : std::clamp(m_foliageEditorState.brushStrength, 0.0f, 1.0f);
        m_terrainBrushHitValid = terrainHit.hit;
        m_terrainBrushSampleX = terrainHit.sampleX;
        m_terrainBrushSampleZ = terrainHit.sampleZ;
        m_terrainBrushHitDistance = terrainHit.distance;
        if (terrainHit.chunk != nullptr)
        {
            m_terrainBrushChunkX = terrainHit.chunk->chunkX;
            m_terrainBrushChunkZ = terrainHit.chunk->chunkZ;
        }
        else
        {
            m_terrainBrushChunkX = 0u;
            m_terrainBrushChunkZ = 0u;
        }

        RenderTerrainBrushPreview(m_terrainBrushPreview);

        if (terrainToolActive
            && m_terrainEditorState.activeTab == TerrainEditorState::Tab::Build
            && viewportOwnsMouseInput
            && input.IsMouseButtonPressed(Platform::MouseButton::Left)
            && TerrainBrushCanModifySamples(
                m_terrainEditorState.buildTool,
                m_terrainEditorState.brushStrength,
                m_terrainEditorState.noiseStrength,
                deltaTime))
        {
            BeginTerrainBrushStroke(activeTerrainEntity);
        }

        if (terrainToolActive
            && m_terrainEditorState.activeTab == TerrainEditorState::Tab::Paint
            && viewportOwnsMouseInput
            && input.IsMouseButtonPressed(Platform::MouseButton::Left)
            && TerrainPaintCanModifySplat(*terrain, m_terrainEditorState.brushStrength))
        {
            BeginTerrainPaintStroke(activeTerrainEntity);
        }

        if (foliageToolActive
            && m_foliageEditorState.toolMode != Scene::FoliagePlacementMode::Single
            && viewportOwnsMouseInput
            && input.IsMouseButtonPressed(Platform::MouseButton::Left)
            && FoliageBrushCanModifyInstances(
                *terrain,
                m_foliageEditorState.toolMode,
                m_foliageEditorState.brushSize,
                m_foliageEditorState.brushStrength,
                m_foliageEditorState.brushDensity,
                m_foliageEditorState.selectedFoliageType,
                deltaTime))
        {
            BeginFoliageStroke(activeTerrainEntity);
        }

        if (terrainToolActive
            && m_terrainEditorState.activeTab == TerrainEditorState::Tab::Build
            && viewportOwnsMouseInput
            && input.IsMouseButtonDown(Platform::MouseButton::Left)
            && TerrainBrushCanModifySamples(
                m_terrainEditorState.buildTool,
                m_terrainEditorState.brushStrength,
                m_terrainEditorState.noiseStrength,
                deltaTime))
        {
            const Vec3 localHitPosition = transform->worldMatrix.Inverse().TransformPoint(terrainHit.worldPosition);
            const bool shiftInvert = m_terrainEditorState.useInvertShortcut
                && (input.IsPhysicalKeyDown(Platform::Key::LeftShift)
                    || input.IsPhysicalKeyDown(Platform::Key::RightShift));
            const bool invertSculpt = (m_terrainEditorState.sculptDirection == TerrainSculptDirection::Lower) ^ shiftInvert;
            f32 flattenTargetHeight = m_terrainEditorState.flattenTargetHeight;
            if (m_terrainEditorState.buildTool == TerrainBuildTool::Flatten
                && m_terrainEditorState.flattenTargetMode == TerrainFlattenTargetMode::BrushSample)
            {
                if (!m_terrainBrushStrokeState.hasFlattenSampleHeight)
                {
                    m_terrainBrushStrokeState.flattenSampleHeight = terrain->GetWorldHeight(terrainHit.sampleX, terrainHit.sampleZ);
                    m_terrainBrushStrokeState.hasFlattenSampleHeight = true;
                }
                flattenTargetHeight = m_terrainBrushStrokeState.flattenSampleHeight;
            }

            Scene::TerrainBrushContext brushContext{};
            brushContext.worldPosition = localHitPosition.Glm();
            brushContext.centerX = terrainHit.sampleX;
            brushContext.centerZ = terrainHit.sampleZ;
            brushContext.radius = ComputeTerrainBrushLocalRadius(transform->worldMatrix, m_terrainEditorState.brushSize);
            brushContext.strength = std::clamp(m_terrainEditorState.brushStrength, 0.0f, 1.0f);
            brushContext.brushShape = ToSceneBrushShape(m_terrainEditorState.brushShape);
            brushContext.brushFalloff = ToSceneBrushFalloff(m_terrainEditorState.brushFalloff);
            brushContext.invert = invertSculpt;
            brushContext.deltaTime = std::max(deltaTime, 0.0f);
            brushContext.smoothIterations = static_cast<u32>(std::max(m_terrainEditorState.smoothIterations, 1));
            brushContext.flattenTargetHeight = flattenTargetHeight;
            brushContext.flattenMode = ToSceneFlattenMode(m_terrainEditorState.flattenMode);
            brushContext.noiseScale = std::max(m_terrainEditorState.noiseScale, 0.01f);
            brushContext.noiseStrength = std::max(m_terrainEditorState.noiseStrength, 0.0f);
            brushContext.noiseMode = ToSceneNoiseMode(m_terrainEditorState.noiseMode);
            brushContext.noiseSeed = m_terrainEditorState.noiseSeed;
            brushContext.recordSampleBeforeEdit = &EditorApp::RecordTerrainSampleBeforeEditCallback;
            brushContext.recordSampleBeforeEditUserData = this;

            Scene::ApplyTerrainBrush(*terrain, ToSceneTerrainBuildTool(m_terrainEditorState.buildTool), brushContext);
            m_state.sceneDirty = true;
        }

        if (terrainToolActive
            && m_terrainEditorState.activeTab == TerrainEditorState::Tab::Paint
            && viewportOwnsMouseInput
            && input.IsMouseButtonDown(Platform::MouseButton::Left)
            && TerrainPaintCanModifySplat(*terrain, m_terrainEditorState.brushStrength))
        {
            const Vec3 localHitPosition = transform->worldMatrix.Inverse().TransformPoint(terrainHit.worldPosition);

            Scene::TerrainPaintBrushContext paintContext{};
            paintContext.worldPosition = localHitPosition.Glm();
            paintContext.centerX = terrainHit.sampleX;
            paintContext.centerZ = terrainHit.sampleZ;
            paintContext.radius = ComputeTerrainBrushLocalRadius(transform->worldMatrix, m_terrainEditorState.brushSize);
            paintContext.strength = std::clamp(m_terrainEditorState.brushStrength, 0.0f, 1.0f);
            paintContext.brushShape = ToSceneBrushShape(m_terrainEditorState.brushShape);
            paintContext.brushFalloff = ToSceneBrushFalloff(m_terrainEditorState.brushFalloff);
            paintContext.deltaTime = std::max(deltaTime, 0.0f);
            paintContext.layerIndex = static_cast<u32>(terrain->selectedPaintLayer);
            paintContext.recordPixelBeforeEdit = &EditorApp::RecordTerrainPaintPixelBeforeEditCallback;
            paintContext.recordPixelBeforeEditUserData = this;

            Scene::ApplyTerrainLayerPaintBrush(*terrain, paintContext);
            m_state.sceneDirty = true;
        }

        const bool foliageContinuousStroke = foliageToolActive
            && m_foliageEditorState.toolMode != Scene::FoliagePlacementMode::Single
            && viewportOwnsMouseInput
            && input.IsMouseButtonDown(Platform::MouseButton::Left);
        const bool foliageSinglePlacement = foliageToolActive
            && m_foliageEditorState.toolMode == Scene::FoliagePlacementMode::Single
            && viewportOwnsMouseInput
            && input.IsMouseButtonPressed(Platform::MouseButton::Left);

        if ((foliageContinuousStroke || foliageSinglePlacement)
            && FoliageBrushCanModifyInstances(
                *terrain,
                m_foliageEditorState.toolMode,
                m_foliageEditorState.brushSize,
                m_foliageEditorState.brushStrength,
                m_foliageEditorState.brushDensity,
                m_foliageEditorState.selectedFoliageType,
                deltaTime))
        {
            // Check if selected foliage type is procedural grass
            const bool isProceduralGrass = (m_foliageEditorState.selectedFoliageType >= 0)
                && (static_cast<usize>(m_foliageEditorState.selectedFoliageType) < terrain->foliage.foliageTypes.size())
                && Scene::IsProceduralGrassRenderType(
                    terrain->foliage.foliageTypes[static_cast<usize>(m_foliageEditorState.selectedFoliageType)].renderType);

            if (isProceduralGrass)
            {
                const glm::vec2 worldXZ(foliageHit.position.x, foliageHit.position.z);
                const float radius = std::max(m_foliageEditorState.brushSize, 0.1f);
                const float strength = std::clamp(m_foliageEditorState.brushStrength, 0.0f, 1.0f) * std::max(m_foliageEditorState.brushDensity, 0.0f);
                const bool erase = (m_foliageEditorState.toolMode == Scene::FoliagePlacementMode::Erase);
                Scene::PaintProceduralGrassDensity(*terrain,
                                                    transform->worldMatrix,
                                                    static_cast<u32>(m_foliageEditorState.selectedFoliageType),
                                                    worldXZ,
                                                    radius,
                                                    strength,
                                                    erase,
                                                    m_foliageEditorState.grassMaskPaintMode);
                m_state.sceneDirty = true;
            }
            else
            {
                Scene::FoliageBrushContext foliageContext{};
                foliageContext.mode = m_foliageEditorState.toolMode;
                foliageContext.worldPosition = foliageHit.position;
                foliageContext.worldNormal = foliageHit.normal;
                foliageContext.surfaceRay = terrainRay;
                foliageContext.useSurfaceRayProjection =
                    (m_foliageEditorState.toolMode == Scene::FoliagePlacementMode::Single)
                    || (foliageHit.surfaceType == Scene::FoliageSurfaceType::StaticMesh);
                foliageContext.brushRadius = std::max(m_foliageEditorState.brushSize, 0.1f);
                foliageContext.brushStrength = std::clamp(m_foliageEditorState.brushStrength, 0.0f, 1.0f);
                foliageContext.density = std::max(m_foliageEditorState.brushDensity, 0.0f);
                foliageContext.selectedFoliageType = (m_foliageEditorState.selectedFoliageType >= 0)
                    ? static_cast<uint32_t>(m_foliageEditorState.selectedFoliageType)
                    : std::numeric_limits<uint32_t>::max();
                foliageContext.deltaTime = std::max(deltaTime, 0.0f);
                foliageContext.recordInstanceAdded = &EditorApp::RecordFoliageInstanceAddedCallback;
                foliageContext.recordInstanceRemoved = &EditorApp::RecordFoliageInstanceRemovedCallback;
                foliageContext.recordInstanceUserData = this;

                if (foliageSinglePlacement)
                {
                    BeginFoliageStroke(activeTerrainEntity);
                }

                foliageContext.strokeId = m_foliageStrokeState.strokeId;

                const usize beforeInstanceCount = terrain->foliage.instances.size();
                const bool wasDirty = terrain->foliage.dirty;
                Scene::ApplyFoliageBrush(
                    registry,
                    *terrain,
                    transform->worldMatrix,
                    foliageContext);
                if (foliageSinglePlacement)
                {
                    EndFoliageStroke();
                }
                if (terrain->foliage.instances.size() != beforeInstanceCount
                    || (!wasDirty && terrain->foliage.dirty))
                {
                    m_state.sceneDirty = true;
                }
            }
        }

        if (m_terrainEditorState.showChunkBoundsDebug)
        {
            for (const Scene::TerrainChunk& chunk : terrain->chunks)
            {
                const AABB chunkLocalBounds = chunk.bounds.IsValid()
                    ? chunk.bounds
                    : Scene::ComputeChunkBounds(*terrain, chunk);
                const AABB chunkWorldBounds = TransformBounds(chunkLocalBounds, transform->worldMatrix);
                if (!chunkWorldBounds.IsValid())
                {
                    continue;
                }

                const u32 clampedLod = std::min(chunk.currentLOD, Scene::TerrainComponent::MaxLODLevels - 1u);
                const Vec3 color = m_terrainEditorState.colorChunkBoundsByLodDebug
                    ? GetTerrainLodDebugColor(clampedLod)
                    : Vec3(0.22f, 0.66f, 0.96f);
                renderer.SubmitEditorBoundsDraw(Render::EditorBoundsDrawDesc{
                    .transform = Mat4x4::TRS(chunkWorldBounds.Center(), Quat::Identity(), chunkWorldBounds.Size()),
                    .color = color,
                });
            }
        }

        if (terrainHit.hit && m_terrainEditorState.showHitPointDebug)
        {
            renderer.SubmitEditorWireDraw(Render::EditorWireDrawDesc{
                .primitive = Render::EditorWirePrimitive::Sphere,
                .transform = Mat4x4::TRS(terrainHit.worldPosition + terrainHit.normal * 0.04f, Quat::Identity(), Vec3(0.15f)),
                .color = Vec3(1.0f, 0.98f, 0.98f),
            });
        }

        if (terrainHit.hit && m_terrainEditorState.showSurfaceNormalDebug)
        {
            const Quat normalRotation = BuildRotationFromUpToNormal(terrainHit.normal);
            renderer.SubmitEditorWireDraw(Render::EditorWireDrawDesc{
                .primitive = Render::EditorWirePrimitive::Cylinder,
                .transform = Mat4x4::TRS(
                    terrainHit.worldPosition + terrainHit.normal * 1.2f,
                    normalRotation,
                    Vec3(0.08f, 1.2f, 0.08f)),
                .color = Vec3(0.95f, 0.36f, 0.22f),
            });
        }
        return;
    }

    CancelTerrainBrushStroke();
    CancelTerrainPaintStroke();
    CancelFoliageStroke();

    if (!terrainToolActive)
    {
        return;
    }

    const TerrainCreationState& state = m_terrainCreationState;
    if (state.width <= 0.0f || state.length <= 0.0f)
    {
        return;
    }

    const Vec3 previewScale(
        std::max(std::fabs(state.width * state.scale.x), 0.001f),
        std::max(std::fabs(state.scale.y) * 0.05f, 0.025f),
        std::max(std::fabs(state.length * state.scale.z), 0.001f));

    const Quat previewRotation = Quat::FromEuler(
        DegToRad(state.rotation.x),
        DegToRad(state.rotation.y),
        DegToRad(state.rotation.z));
    const Vec3 previewCenter = state.position
        + previewRotation.RotateVector(Vec3(previewScale.x * 0.5f, 0.0f, previewScale.z * 0.5f));

    renderer.SubmitEditorWireDraw(Render::EditorWireDrawDesc{
        .primitive = Render::EditorWirePrimitive::Cube,
        .transform = Mat4x4::TRS(previewCenter, previewRotation, previewScale),
        .color = (state.mode == TerrainCreationState::Mode::ImportData)
            ? Vec3(0.36f, 0.70f, 0.98f)
            : Vec3(0.32f, 0.90f, 0.48f),
    });
}

void EditorApp::SyncTerrainEntityPresentation(ECS::Entity terrainEntity)
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr || !m_ctx->registry->IsAlive(terrainEntity))
    {
        return;
    }

    ECS::Registry& registry = *m_ctx->registry;
    Scene::TerrainComponent* terrain = registry.TryGetComponent<Scene::TerrainComponent>(terrainEntity);
    Scene::MeshComponent* mesh = registry.TryGetComponent<Scene::MeshComponent>(terrainEntity);
    Scene::TransformComponent* transform = registry.TryGetComponent<Scene::TransformComponent>(terrainEntity);
    Physics::ColliderComponent* collider = registry.TryGetComponent<Physics::ColliderComponent>(terrainEntity);
    if (terrain == nullptr || mesh == nullptr || collider == nullptr)
    {
        return;
    }

    if (transform != nullptr)
    {
        static_cast<void>(NormalizeTerrainFootprintScale(*transform, *terrain));

        const bool legacyPlaceholderCollider = collider->type == Physics::ColliderType::Plane
            && std::fabs(collider->centerOffset.x - 0.5f) <= 0.0001f
            && std::fabs(collider->centerOffset.z - 0.5f) <= 0.0001f
            && std::fabs(collider->planeExtents.x - 0.5f) <= 0.0001f
            && std::fabs(collider->planeExtents.z - 0.5f) <= 0.0001f;

        if (legacyPlaceholderCollider)
        {
            const f32 safeWidth = std::max(terrain->width, 0.001f);
            const f32 safeLength = std::max(terrain->length, 0.001f);
            transform->localScale.x /= safeWidth;
            transform->localScale.z /= safeLength;
            transform->dirty = true;
        }
    }

    mesh->geometryType = Scene::MeshGeometryType::TerrainPatch;
    mesh->meshAssetId = Asset::AssetID::Invalid();
    const Asset::AssetID terrainBaseMaterial = Scene::ResolveTerrainBaseMaterial(*terrain);
    mesh->materialAssetId = terrainBaseMaterial;
    if (mesh->materialSlots.empty())
    {
        mesh->materialSlots.resize(1, terrainBaseMaterial);
    }
    else
    {
        mesh->materialSlots[0] = terrainBaseMaterial;
    }
    mesh->castShadows = terrain->castShadows;
    if (mesh->subMeshCastShadows.empty())
    {
        mesh->subMeshCastShadows.resize(1, terrain->castShadows ? 1u : 0u);
    }
    else
    {
        mesh->subMeshCastShadows[0] = terrain->castShadows ? 1u : 0u;
    }

    collider->type = Physics::ColliderType::Plane;
    collider->centerOffset = Vec3(terrain->width * 0.5f, 0.0f, terrain->length * 0.5f);
    collider->planeExtents = Vec3(
        std::max(terrain->width * 0.5f, 0.0005f),
        0.05f,
        std::max(terrain->length * 0.5f, 0.0005f));
    collider->dirty = true;
}

void EditorApp::CreateTerrainFromState(const TerrainCreationState& state)
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        return;
    }

    if (state.terrainType != Scene::TerrainType::Static)
    {
        GEN_LOG_INFO(kLogCategory, "[Terrain] Terrain type not implemented yet.");
        return;
    }

    ECS::Registry& registry = *m_ctx->registry;
    ECS::Entity terrainEntity = ::Genesis::Editor::CreatePrimitiveEntity(registry, Scene::MeshGeometryType::TerrainPatch);

    if (auto* transform = registry.TryGetComponent<Scene::TransformComponent>(terrainEntity))
    {
        transform->localPosition = state.position;
        transform->localRotation = Quat::FromEuler(
            DegToRad(state.rotation.x),
            DegToRad(state.rotation.y),
            DegToRad(state.rotation.z));
        transform->localScale = state.scale;
        transform->dirty = true;
    }

    if (auto* mesh = registry.TryGetComponent<Scene::MeshComponent>(terrainEntity))
    {
        mesh->geometryType = Scene::MeshGeometryType::TerrainPatch;
        mesh->materialAssetId = state.material;
        if (mesh->materialSlots.empty())
        {
            mesh->materialSlots.resize(1, Asset::AssetID::Invalid());
        }
        mesh->materialSlots[0] = state.material;
        if (mesh->subMeshCastShadows.empty())
        {
            mesh->subMeshCastShadows.resize(1, 1u);
        }
        if (mesh->subMeshEnableCollisions.empty())
        {
            mesh->subMeshEnableCollisions.resize(1, 1u);
        }
    }

    if (auto* collider = registry.TryGetComponent<Physics::ColliderComponent>(terrainEntity))
    {
        collider->type = Physics::ColliderType::Plane;
        collider->centerOffset = Vec3(state.width * 0.5f, 0.0f, state.length * 0.5f);
        collider->planeExtents = Vec3(
            std::max(state.width * 0.5f, 0.0005f),
            0.05f,
            std::max(state.length * 0.5f, 0.0005f));
        collider->dirty = true;
    }

    Scene::TerrainComponent terrain{};
    terrain.type = state.terrainType;
    terrain.chunkResolution = static_cast<u32>(std::max(state.chunkResolution, 2));
    terrain.Initialize(static_cast<u32>(std::max(state.heightResolution, 2)));
    terrain.SetDimensions(state.width, state.length, state.maxHeight);
    terrain.SetDetailResolution(static_cast<u32>(std::max(state.detailResolution, 1)));
    terrain.SetLodDistance(state.lodDistance);
    terrain.lodDistances = { 0.0f, 80.0f, 180.0f, 350.0f };
    terrain.lodDistance = terrain.lodDistances[1];
    terrain.maxRenderDistance = 1500.0f;
    terrain.material = state.material;

    bool heightmapReady = true;
    if (state.mode == TerrainCreationState::Mode::ImportData)
    {
        Scene::TerrainHeightmapImportSettings importSettings{};
        importSettings.filePath = state.heightmapPath;
        importSettings.resizeToTerrainResolution = true;
        importSettings.flipX = state.flipX;
        importSettings.flipZ = state.flipZ;
        importSettings.invert = state.invertHeightmap;
        importSettings.heightScale = state.importHeightScale;
        importSettings.heightOffset = state.importHeightOffset;
        importSettings.normalize = state.normalizeHeightmap;
        heightmapReady = Scene::ImportTerrainHeightmap(terrain, importSettings);
    }
    else if (state.baseHeightMode == Scene::TerrainBaseHeightMode::Noise)
    {
        Scene::GenerateNoiseHeightmap(terrain, state.noiseSettings);
    }
    else
    {
        std::fill(terrain.heightData.begin(), terrain.heightData.end(), 0.0f);
        Scene::MarkAllChunksDirty(terrain);
    }

    if (!heightmapReady)
    {
        registry.DestroyEntity(terrainEntity);
        GEN_LOG_WARN(kLogCategory, "[Terrain] Terrain import failed; created entity was discarded.");
        return;
    }

    registry.AddComponent<Scene::TerrainComponent>(terrainEntity, terrain);
    SyncTerrainEntityPresentation(terrainEntity);

    AssignUniqueEntityName(terrainEntity, registry, "Terrain");
    m_state.selectedEntity = terrainEntity;
    m_state.selectedSubMeshIndex = EditorState::kInvalidSubMeshIndex;
    m_state.sceneDirty = true;

    GEN_LOG_INFO(kLogCategory,
                 (state.mode == TerrainCreationState::Mode::ImportData)
                     ? "[Terrain] Imported static terrain (%.1fm x %.1fm)."
                     : "[Terrain] Created static terrain with generated mesh (%.1fm x %.1fm).",
                 state.width,
                 state.length);
}

void EditorApp::CreatePrimitiveEntity(i32 primitiveTypeRaw)
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        return;
    }

    Scene::MeshGeometryType type = static_cast<Scene::MeshGeometryType>(primitiveTypeRaw);
    ECS::Entity e = ::Genesis::Editor::CreatePrimitiveEntity(*m_ctx->registry, type);
    m_state.selectedEntity = e;
}

void EditorApp::CreateDirectionalLightEntity()
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        return;
    }

    ECS::Entity e = m_ctx->registry->CreateEntity();
    m_ctx->registry->AddComponent<Scene::TransformComponent>(e);
    m_ctx->registry->AddComponent<Scene::ActiveComponent>(e, Scene::ActiveComponent{});
    m_ctx->registry->AddComponent<Scene::DirectionalLightComponent>(e);
    AssignUniqueEntityName(e, *m_ctx->registry, "Directional Light");
    m_state.selectedEntity = e;
}

void EditorApp::CreatePointLightEntity()
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        return;
    }

    ECS::Entity e = m_ctx->registry->CreateEntity();
    m_ctx->registry->AddComponent<Scene::TransformComponent>(e);
    m_ctx->registry->AddComponent<Scene::ActiveComponent>(e, Scene::ActiveComponent{});
    m_ctx->registry->AddComponent<Scene::PointLightComponent>(e);
    AssignUniqueEntityName(e, *m_ctx->registry, "Point Light");
    m_state.selectedEntity = e;
}

void EditorApp::CreateSpotLightEntity()
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        return;
    }

    ECS::Entity e = m_ctx->registry->CreateEntity();
    m_ctx->registry->AddComponent<Scene::TransformComponent>(e);
    m_ctx->registry->AddComponent<Scene::ActiveComponent>(e, Scene::ActiveComponent{});
    m_ctx->registry->AddComponent<Scene::SpotLightComponent>(e);
    AssignUniqueEntityName(e, *m_ctx->registry, "Spot Light");
    m_state.selectedEntity = e;
}

void EditorApp::CreateCameraEntity()
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        return;
    }

    ECS::Registry& registry = *m_ctx->registry;
    ECS::Entity e = registry.CreateEntity();

    Scene::TransformComponent transform{};
    transform.localPosition = m_camera.GetCamera().position;
    transform.localRotation = m_camera.GetCamera().orientation;
    transform.dirty = true;
    registry.AddComponent<Scene::TransformComponent>(e, transform);
    registry.AddComponent<Scene::ActiveComponent>(e, Scene::ActiveComponent{});

    Scene::CameraComponent cameraComponent{};
    cameraComponent.camera = m_camera.GetCamera();
    cameraComponent.isActive = true;
    registry.AddComponent<Scene::CameraComponent>(e, cameraComponent);

    ECS::Query<ECS::Write<Scene::CameraComponent>> cameraQuery(registry);
    cameraQuery.ForEachWithEntity([e](ECS::Entity entity, Scene::CameraComponent& camera)
    {
        camera.isActive = (entity == e);
    });

    AssignUniqueEntityName(e, registry, "Camera");
    m_state.selectedEntity = e;
}

void EditorApp::CreateSkylightEntity()
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        return;
    }

    ECS::Entity e = m_ctx->registry->CreateEntity();
    m_ctx->registry->AddComponent<Scene::TransformComponent>(e);
    m_ctx->registry->AddComponent<Scene::ActiveComponent>(e, Scene::ActiveComponent{});
    m_ctx->registry->AddComponent<Scene::SkylightComponent>(e);
    AssignUniqueEntityName(e, *m_ctx->registry, "Skylight");
    m_state.selectedEntity = e;
}

void EditorApp::CreateSkyboxEntity()
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        return;
    }

    ECS::Entity e = m_ctx->registry->CreateEntity();
    m_ctx->registry->AddComponent<Scene::TransformComponent>(e);
    m_ctx->registry->AddComponent<Scene::ActiveComponent>(e, Scene::ActiveComponent{});
    m_ctx->registry->AddComponent<Scene::SkyboxComponent>(e);
    AssignUniqueEntityName(e, *m_ctx->registry, "Skybox");
    m_state.selectedEntity = e;
}

void EditorApp::CreateParticleSystemEntity()
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        return;
    }

    ECS::Entity e = m_ctx->registry->CreateEntity();
    m_ctx->registry->AddComponent<Scene::TransformComponent>(e);
    m_ctx->registry->AddComponent<Scene::ActiveComponent>(e, Scene::ActiveComponent{});
    m_ctx->registry->AddComponent<Scene::ParticleSystemComponent>(e);
    AssignUniqueEntityName(e, *m_ctx->registry, "Particle System");
    m_state.selectedEntity = e;
}

bool EditorApp::ImportAssetsToDirectory(const std::filesystem::path& destinationDirectory)
{
    std::vector<std::string> selectedFiles;
    if (!OpenNativeOpenFileDialog(
            "Import Assets",
            "Supported Assets|*.png;*.jpg;*.jpeg;*.tga;*.bmp;*.gltf;*.glb;*.fbx;*.obj;*.dae;*.3ds;*.ply;*.stl;*.x;*.blend;*.gmat|All Files (*.*)|*.*",
            true,
            selectedFiles))
    {
        return false;
    }

    m_pendingImportDestination = destinationDirectory;
    m_pendingImportSourceFiles = selectedFiles;
    m_pendingImportSettings = Asset::ImportSettings{};
    m_pendingImportSettings.mesh.generateNormals = true;
    m_pendingImportSettings.mesh.generateTangents = true;
    m_pendingImportSettings.mesh.joinIdenticalVerts = true;
    m_pendingImportSettings.mesh.optimizeMeshes = true;
    m_pendingImportSettings.mesh.importAnimations = true;
    m_pendingImportSettings.mesh.combineMeshes = true;
    m_pendingImportSettings.mesh.preserveNodeInstancing = false;
    m_pendingImportSettings.mesh.extractTextures = true;
    m_pendingImportSettings.mesh.extractMaterials = true;
    m_pendingImportSettings.mesh.generateCollisions = false;
    m_pendingImportSettings.mesh.scaleFactor = 1.0f;

    m_openImportOptionsModalNextFrame = true;
    return true;
}

void EditorApp::DrawImportOptionsModal()
{
    if (m_openImportOptionsModalNextFrame)
    {
        ImGui::OpenPopup("Import Assets Options");
        m_openImportOptionsModalNextFrame = false;
    }

    bool keepOpen = true;
    if (!ImGui::BeginPopupModal("Import Assets Options", &keepOpen, ImGuiWindowFlags_AlwaysAutoResize))
    {
        if (!keepOpen)
        {
            m_pendingImportSourceFiles.clear();
        }
        return;
    }

    if (m_pendingImportSourceFiles.empty())
    {
        ImGui::TextDisabled("No pending files selected.");
        if (ImGui::Button("Close"))
        {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
        return;
    }

    if (ImGui::CollapsingHeader("Import Summary", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::Text("Files: %d", static_cast<int>(m_pendingImportSourceFiles.size()));
        ImGui::TextWrapped("Destination: %s", m_pendingImportDestination.string().c_str());
    }

    if (ImGui::CollapsingHeader("Selected Files", ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (ImGui::BeginChild("##PendingImportFiles", ImVec2(520.0f, 120.0f), true))
        {
            for (const std::string& file : m_pendingImportSourceFiles)
            {
                ImGui::TextUnformatted(file.c_str());
            }
        }
        ImGui::EndChild();
    }

    ImGui::Separator();

    Asset::MeshImportSettings& mesh = m_pendingImportSettings.mesh;
    if (ImGui::CollapsingHeader("Geometry Processing", ImGuiTreeNodeFlags_DefaultOpen))
    {
        static_cast<void>(ImGui::Checkbox("Generate Normals", &mesh.generateNormals));
        static_cast<void>(ImGui::Checkbox("Generate Tangents", &mesh.generateTangents));
        static_cast<void>(ImGui::Checkbox("Join Identical Vertices", &mesh.joinIdenticalVerts));
        static_cast<void>(ImGui::Checkbox("Optimize Meshes", &mesh.optimizeMeshes));
    }

    if (ImGui::CollapsingHeader("Animation and Instancing", ImGuiTreeNodeFlags_DefaultOpen))
    {
        static_cast<void>(ImGui::Checkbox("Import Animations", &mesh.importAnimations));
        static_cast<void>(ImGui::Checkbox("Combine Meshes (material compaction)", &mesh.combineMeshes));
        static_cast<void>(ImGui::Checkbox("Preserve Node Instancing Manifest", &mesh.preserveNodeInstancing));
    }

    if (ImGui::CollapsingHeader("Material Extraction", ImGuiTreeNodeFlags_DefaultOpen))
    {
        static_cast<void>(ImGui::Checkbox("Extract Textures", &mesh.extractTextures));
        static_cast<void>(ImGui::Checkbox("Extract Materials", &mesh.extractMaterials));
    }

    if (ImGui::CollapsingHeader("Collision and Scale", ImGuiTreeNodeFlags_DefaultOpen))
    {
        static_cast<void>(ImGui::Checkbox("Generate Collisions", &mesh.generateCollisions));
        static_cast<void>(ImGui::DragFloat("Scale Factor", &mesh.scaleFactor, 0.01f, 0.001f, 100.0f, "%.3f"));
    }

    if (mesh.extractMaterials && !mesh.extractTextures)
    {
        mesh.extractTextures = true;
    }
    mesh.scaleFactor = std::max(mesh.scaleFactor, 0.001f);

    ImGui::Separator();

    if (ImGui::Button("Cancel", ImVec2(140.0f, 0.0f)))
    {
        m_pendingImportSourceFiles.clear();
        ImGui::CloseCurrentPopup();
    }

    ImGui::SameLine();
    if (ImGui::Button("Import", ImVec2(140.0f, 0.0f)))
    {
        std::error_code ec;
        std::filesystem::create_directories(m_pendingImportDestination, ec);

        u32 importedCount = 0;
        for (const std::string& sourceFile : m_pendingImportSourceFiles)
        {
            std::filesystem::path src(sourceFile);
            if (!std::filesystem::exists(src, ec))
            {
                continue;
            }

            std::filesystem::path dst = m_pendingImportDestination / src.filename();
            ec.clear();
            std::filesystem::copy_file(src, dst, std::filesystem::copy_options::overwrite_existing, ec);
            if (ec)
            {
            }

            if (m_assetImporter != nullptr)
            {
                std::string dstString = dst.string();
                NormalizeSlashes(dstString);

                Asset::ImportSettings requestSettings = m_pendingImportSettings;
                requestSettings.assetType = Asset::AssetImporter::DetectAssetType(
                    StringView(dstString.c_str(), dstString.size()));

                const bool importerSupportsType =
                    requestSettings.assetType == Asset::GenaAssetType::Mesh
                    || requestSettings.assetType == Asset::GenaAssetType::Texture;
                if (!importerSupportsType)
                {
                    continue;
                }

                const usize srcCopy = std::min(dstString.size(), sizeof(requestSettings.sourcePath) - 1u);
                std::memcpy(requestSettings.sourcePath, dstString.c_str(), srcCopy);
                requestSettings.sourcePath[srcCopy] = '\0';
                requestSettings.outputPath[0] = '\0';

                static_cast<void>(m_assetImporter->RequestReimport(
                    StringView(dstString.c_str(), dstString.size()),
                    StringView(),
                    requestSettings.assetType,
                    &requestSettings));

                static_cast<void>(m_assetImporter->ApplyImportSettings(requestSettings));
            }
        }

        if (importedCount > 0)
        {
            m_assetBrowserPanel.Refresh();
            GEN_LOG_INFO(kLogCategory, "[EditorApp] Imported %u asset(s)", importedCount);
        }

        m_pendingImportSourceFiles.clear();
        ImGui::CloseCurrentPopup();
    }

    ImGui::EndPopup();
}

void EditorApp::LoadRecentScenes()
{
    m_recentScenes.clear();

    std::FILE* file = nullptr;
    const std::string path = m_RecentScenesPath.string();
    fopen_s(&file, path.c_str(), "rb");
    if (file == nullptr)
    {
        return;
    }

    char line[2048]{};
    while (std::fgets(line, static_cast<int>(sizeof(line)), file) != nullptr)
    {
        usize len = std::strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
        {
            line[--len] = '\0';
        }

        if (line[0] == '\0')
        {
            continue;
        }

        m_recentScenes.emplace_back(line);
        if (m_recentScenes.size() >= kMaxRecentScenes)
        {
            break;
        }
    }

    std::fclose(file);
}

void EditorApp::SaveRecentScenes() const
{
    std::FILE* file = nullptr;
    const std::string path = m_RecentScenesPath.string();
    fopen_s(&file, path.c_str(), "wb");
    if (file == nullptr)
    {
        return;
    }

    const usize count = std::min(m_recentScenes.size(), kMaxRecentScenes);
    for (usize i = 0; i < count; ++i)
    {
        std::fprintf(file, "%s\n", m_recentScenes[i].c_str());
    }

    std::fclose(file);
}

void EditorApp::AddRecentScene(const char* scenePath)
{
    if (scenePath == nullptr || scenePath[0] == '\0')
    {
        return;
    }

    std::string normalized(scenePath);
    NormalizeSlashes(normalized);

    m_recentScenes.erase(
        std::remove(m_recentScenes.begin(), m_recentScenes.end(), normalized),
        m_recentScenes.end());

    m_recentScenes.insert(m_recentScenes.begin(), normalized);
    if (m_recentScenes.size() > kMaxRecentScenes)
    {
        m_recentScenes.resize(kMaxRecentScenes);
    }

    SaveRecentScenes();
}

// ── Play Mode ───────────────────────────────────────────────────────────────

void EditorApp::EnterPlayMode()
{
    if (m_state.mode == EditorMode::Play)
    {
        return;
    }

    if (!BeginRuntimePlaySession())
    {
        GEN_LOG_ERROR(kLogCategory, "[EditorApp] Failed to enter play mode (runtime world boot failed)");
        return;
    }

    GEN_LOG_INFO(kLogCategory, "[EditorApp] Entering play mode");
    m_state.mode = EditorMode::Play;
    m_state.simClockState = SimulationClockState::Playing;
    m_playFixedAccumulator = 0.0;
    m_pendingStepTicks = 0;

    Physics::ClearCharacterControllerState();
    Physics::ClearQueryCaches();
}

void EditorApp::ExitPlayMode()
{
    if (m_state.mode != EditorMode::Play)
    {
        return;
    }

    GEN_LOG_INFO(kLogCategory, "[EditorApp] Exiting play mode");
    SetPlayModeMouseCapture(false);
    EndRuntimePlaySession();
    m_state.mode = EditorMode::Edit;
    m_state.simClockState = SimulationClockState::Stopped;
    m_playFixedAccumulator = 0.0;
    m_pendingStepTicks = 0;
}

void EditorApp::SetPlayModeMouseCapture(bool enabled)
{
    if (m_ctx == nullptr || m_ctx->platform == nullptr)
    {
        return;
    }

    Platform::Window& window = m_ctx->platform->GetWindow();
    const Platform::Window::MouseCaptureMode targetMode = enabled
        ? Platform::Window::MouseCaptureMode::Captured
        : Platform::Window::MouseCaptureMode::Released;

    if (window.GetMouseCaptureMode() == targetMode)
    {
        return;
    }

    window.SetMouseCaptureMode(targetMode);
    m_ctx->GetInput().ResetMouseDelta();
}

bool EditorApp::BeginRuntimePlaySession()
{
    if (m_ctx == nullptr || m_ctx->systemAllocator == nullptr || m_editorRegistry == nullptr)
    {
        return false;
    }

    EndRuntimePlaySession();

    m_runtimeRegistry = new ECS::Registry(m_ctx->systemAllocator);
    CopyRegistryToRegistry(*m_editorRegistry, *m_runtimeRegistry, m_ctx->systemAllocator);
    HydrateMeshCollisionMetadata(*m_runtimeRegistry, m_assetDatabase);
    if (!HydrateLinkedAnimatorControllers(*m_runtimeRegistry, m_assetDatabase, m_cachedProjectRootStr.c_str()))
    {
        GEN_LOG_WARN(kLogCategory,
                     "[EditorApp] Entering play mode with one or more linked animator controllers unresolved.");
    }

    // Deterministic startup order:
    // 1) Activate runtime world registry clone.
    // 2) Configure gameplay world dependencies.
    // 3) Bind action map/context.
    // 4) Dispatch OnBeginPlay.
    m_ctx->registry = m_runtimeRegistry;

    // If the scene has authored cameras but none is marked active,
    // activate the first camera (prefer one that has a transform).
    {
        bool hasActiveRuntimeCamera = false;
        ECS::Entity firstRuntimeCamera = ECS::Entity::Invalid();
        ECS::Entity firstRuntimeCameraWithTransform = ECS::Entity::Invalid();

        ECS::Query<ECS::Write<Scene::CameraComponent>> cameraQuery(*m_runtimeRegistry);
        cameraQuery.ForEachWithEntity(
            [&](ECS::Entity entity, Scene::CameraComponent& camera)
            {
                if (!Scene::IsEntityActiveInHierarchy(entity, *m_runtimeRegistry))
                {
                    return;
                }

                if (!firstRuntimeCamera.IsValid())
                {
                    firstRuntimeCamera = entity;
                }

                if (!firstRuntimeCameraWithTransform.IsValid()
                    && m_runtimeRegistry->TryGetComponent<Scene::TransformComponent>(entity) != nullptr)
                {
                    firstRuntimeCameraWithTransform = entity;
                }

                if (camera.isActive)
                {
                    hasActiveRuntimeCamera = true;
                }
            });

        if (!hasActiveRuntimeCamera)
        {
            const ECS::Entity cameraToActivate = firstRuntimeCameraWithTransform.IsValid()
                ? firstRuntimeCameraWithTransform
                : firstRuntimeCamera;
            if (cameraToActivate.IsValid())
            {
                if (auto* cameraComponent =
                        m_runtimeRegistry->TryGetComponent<Scene::CameraComponent>(cameraToActivate);
                    cameraComponent != nullptr)
                {
                    cameraComponent->isActive = true;
                    GEN_LOG_INFO(
                        kLogCategory,
                        "[EditorApp] Activated runtime camera entity %u for play mode",
                        cameraToActivate.index);
                }
            }
        }
    }

    // Rebuild runtime action map at Play start to avoid stale/cleared bindings
    // across editor sessions and hot-reload style transitions.
    BuildDefaultRuntimeActionMap();

    m_gameplayWorld.Configure(m_runtimeRegistry, m_ctx->scheduler);
    m_gameplayWorld.SetInputActionMap(&m_runtimeActionMap);
    m_gameplayWorld.SetInputContext(StringId("Game"));

    if (m_characterControllerSystem != nullptr)
    {
        m_gameplayWorld.Subsystems().Register(m_characterControllerSystem);
    }
    if (m_orbitCameraSystem != nullptr)
    {
        m_gameplayWorld.Subsystems().Register(m_orbitCameraSystem);
    }
    if (m_abilitySystem != nullptr)
    {
        m_gameplayWorld.Subsystems().Register(m_abilitySystem);
    }
    if (m_luaScriptSystem != nullptr)
    {
        m_gameplayWorld.Subsystems().Register(m_luaScriptSystem);
    }
    if (m_animatorEventSystem != nullptr)
    {
        m_gameplayWorld.Subsystems().Register(m_animatorEventSystem);
    }
    if (m_visualScriptSystem != nullptr)
    {
        m_gameplayWorld.Subsystems().Register(m_visualScriptSystem);
        const std::string projectRootStr = m_ProjectRoot.string();
        m_visualScriptSystem->SetProjectRoot(projectRootStr.c_str());
    }

    m_gameplayWorld.BeginPlay();

    m_state.ClearSelection();
    m_selectionSystem.Clear();
    m_subMeshProxyStore.Clear();
    return true;
}

void EditorApp::EndRuntimePlaySession()
{
    m_gameplayWorld.EndPlay();

    if (m_ctx != nullptr)
    {
        m_ctx->registry = m_editorRegistry;
    }

    if (m_runtimeRegistry != nullptr)
    {
        delete m_runtimeRegistry;
        m_runtimeRegistry = nullptr;
    }
}

void EditorApp::BuildDefaultRuntimeActionMap()
{
    m_runtimeActionMap.actions.clear();
    m_runtimeActionMap.bindings.clear();
    m_runtimeActionMap.defaultContext = StringId("Game");

    auto addGameBinding = [this](StringId action,
                                 Platform::Key key,
                                 Gameplay::InputBindingType type,
                                 f32 scale)
    {
        // Register both scancode-based (layout-independent) and logical-key
        // bindings so gameplay controls remain functional across input backends.
        m_runtimeActionMap.bindings.push_back(Gameplay::InputActionBinding{
            .action = action,
            .context = StringId{},
            .key = key,
            .physicalKey = true,
            .type = type,
            .scale = scale,
        });
        m_runtimeActionMap.bindings.push_back(Gameplay::InputActionBinding{
            .action = action,
            .context = StringId{},
            .key = key,
            .physicalKey = false,
            .type = type,
            .scale = scale,
        });
    };

    m_runtimeActionMap.actions.push_back(Gameplay::InputActionDefinition{
        .action = StringId("Move.Forward"),
        .valueType = Gameplay::InputActionValueType::Axis1D,
        .deadZone = 0.05f,
    });
    m_runtimeActionMap.actions.push_back(Gameplay::InputActionDefinition{
        .action = StringId("Move.Right"),
        .valueType = Gameplay::InputActionValueType::Axis1D,
        .deadZone = 0.05f,
    });
    m_runtimeActionMap.actions.push_back(Gameplay::InputActionDefinition{
        .action = StringId("Jump"),
        .valueType = Gameplay::InputActionValueType::Button,
        .deadZone = 0.0f,
    });
    m_runtimeActionMap.actions.push_back(Gameplay::InputActionDefinition{
        .action = StringId("Interact"),
        .valueType = Gameplay::InputActionValueType::Button,
        .deadZone = 0.0f,
    });

    addGameBinding(StringId("Move.Forward"), Platform::Key::W, Gameplay::InputBindingType::AxisPositive, 1.0f);
    addGameBinding(StringId("Move.Forward"), Platform::Key::S, Gameplay::InputBindingType::AxisNegative, 1.0f);
    addGameBinding(StringId("Move.Right"), Platform::Key::D, Gameplay::InputBindingType::AxisPositive, 1.0f);
    addGameBinding(StringId("Move.Right"), Platform::Key::A, Gameplay::InputBindingType::AxisNegative, 1.0f);
    addGameBinding(StringId("Jump"), Platform::Key::Space, Gameplay::InputBindingType::Button, 1.0f);
    addGameBinding(StringId("Interact"), Platform::Key::E, Gameplay::InputBindingType::Button, 1.0f);
}

void EditorApp::PausePlayMode()
{
    if (m_state.mode != EditorMode::Play || m_state.simClockState != SimulationClockState::Playing)
    {
        return;
    }

    m_state.simClockState = SimulationClockState::Paused;
    m_playFixedAccumulator = 0.0;
    GEN_LOG_INFO(kLogCategory, "[EditorApp] Play mode paused");
}

void EditorApp::ResumePlayMode()
{
    if (m_state.mode != EditorMode::Play || m_state.simClockState != SimulationClockState::Paused)
    {
        return;
    }

    m_state.simClockState = SimulationClockState::Playing;
    m_playFixedAccumulator = 0.0;
    m_pendingStepTicks = 0;
    GEN_LOG_INFO(kLogCategory, "[EditorApp] Play mode resumed");
}

void EditorApp::StepPlayMode()
{
    if (m_state.mode != EditorMode::Play)
    {
        return;
    }
    if (m_state.simClockState != SimulationClockState::Paused
        && m_state.simClockState != SimulationClockState::Stepping)
    {
        return;
    }

    m_state.simClockState = SimulationClockState::Stepping;
    ++m_pendingStepTicks;
}

void EditorApp::SnapshotScene()
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr || m_ctx->systemAllocator == nullptr)
    {
        return;
    }

    Scene::World tempWorld(m_ctx->systemAllocator, "SnapshotWorld");

    // Copy current registry entities into the temp world for serialization.
    ECS::Registry& src = *m_ctx->registry;
    ECS::Registry& dst = tempWorld.GetRegistry();
    CopyRegistryToRegistry(src, dst, m_ctx->systemAllocator);

    tempWorld.SetActive(true);

    Scene::SceneSerializer serializer(m_ctx->systemAllocator);
    auto result = serializer.SaveWorld(tempWorld, StringView(kSnapshotPath));
    if (result.IsOk())
    {
        m_hasSnapshot = true;
        GEN_LOG_INFO(kLogCategory, "[EditorApp] Scene snapshot saved");
    }
    else
    {
        GEN_LOG_ERROR(kLogCategory, "[EditorApp] Failed to save scene snapshot");
    }
}

void EditorApp::RestoreScene()
{
    if (!m_hasSnapshot || m_ctx == nullptr || m_ctx->registry == nullptr ||
        m_ctx->systemAllocator == nullptr)
    {
        return;
    }

    Scene::World loadWorld(m_ctx->systemAllocator, "RestoreWorld");
    Scene::SceneSerializer serializer(m_ctx->systemAllocator);

    auto loadResult = serializer.LoadWorld(loadWorld, StringView(kSnapshotPath));
    if (loadResult.IsError())
    {
        GEN_LOG_ERROR(kLogCategory, "[EditorApp] Failed to load scene snapshot");
        return;
    }

    // Clear existing registry and repopulate from snapshot.
    ECS::Registry& dst = *m_ctx->registry;
    ECS::Registry& src = loadWorld.GetRegistry();

    ClearRegistryEntities(dst, m_ctx->systemAllocator);
    CopyRegistryToRegistry(src, dst, m_ctx->systemAllocator);
    static_cast<void>(FinalizeLoadedSceneRegistry(dst,
                                                  m_assetDatabase,
                                                  m_ctx->assetRegistry,
                                                  m_ctx->assetLoader,
                                                  m_cachedProjectRootStr.c_str(),
                                                  false));

    m_hasSnapshot = false;
    m_state.ClearSelection();
    m_selectionSystem.Clear();
    m_subMeshProxyStore.Clear();

    GEN_LOG_INFO(kLogCategory, "[EditorApp] Scene restored from snapshot");
}

} // namespace Genesis::Editor
