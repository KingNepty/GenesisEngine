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
#include <Genesis/Runtime/ModuleManager.h>
#include <Genesis/Runtime/EngineContext.h>
#include <Genesis/Runtime/EngineConfig.h>
#include <Genesis/Runtime/AssetManager.h>
#include <Genesis/Runtime/RenderPrepSystem.h>
#include <Genesis/Runtime/LuaScriptSystem.h>
#include <Genesis/Runtime/AnimatorEventSystem.h>
#include <Genesis/Runtime/Profiling/CPUTimer.h>
#include <Genesis/Runtime/Profiling/ProfilerManager.h>
#include <Genesis/Gameplay/GameplayWorld.h>
#include <Genesis/Gameplay/InputActionMap.h>
#include <Genesis/Gameplay/GameplayComponents.h>
#include <Genesis/Gameplay/AbilitySystem.h>
#include <Genesis/Physics/PhysicsComponents.h>
#include <Genesis/Physics/PhysicsSystem.h>
#include <Genesis/Physics/CharacterControllerSystem.h>
#include <Genesis/Physics/OrbitCameraSystem.h>
#include <Genesis/Physics/PhysicsNarrowphase.h>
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
#include <cmath>
#include <cstdio>
#include <cstring>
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
static constexpr const char* kSnapshotPath = ".editor_snapshot.gscene";
static constexpr const char* kProjectAssetsFolderName = "ProjectAssets";
static constexpr const char* kImporterRelativePath = "build/bin/Debug/GenesisImporter.exe";
static constexpr const char* kPanelLayoutFileName = ".editor_panels.cfg";
static constexpr const char* kRecentScenesFileName = ".editor_recent_scenes.cfg";
static constexpr const char* kEditorSettingsFileName = ".editor_settings.cfg";
static constexpr const char* kSceneCameraStateFileSuffix = ".editorcam.cfg";
static constexpr usize kMaxRecentScenes = 10;
static constexpr f32 kTerrainHeightEqualityEpsilon = 1e-6f;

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

    if (ImGui::BeginCombo("Noise Type", GetNoiseTypeLabel(noise.type)))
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
    if (ImGui::InputInt("Seed", &seed))
    {
        noise.seed = static_cast<u32>(std::max(seed, 0));
        changed = true;
    }

    if (ImGui::DragFloat("Frequency", &noise.frequency, 0.001f, 0.000001f, 1000.0f, "%.6f"))
    {
        noise.frequency = std::max(noise.frequency, 0.000001f);
        changed = true;
    }

    int octaves = static_cast<int>(noise.octaves);
    if (ImGui::InputInt("Octaves", &octaves))
    {
        noise.octaves = static_cast<u32>(std::max(octaves, 1));
        changed = true;
    }

    if (ImGui::DragFloat("Lacunarity", &noise.lacunarity, 0.01f, 0.000001f, 16.0f, "%.3f"))
    {
        noise.lacunarity = std::max(noise.lacunarity, 0.000001f);
        changed = true;
    }
    if (ImGui::DragFloat("Persistence", &noise.persistence, 0.01f, 0.0f, 1.0f, "%.3f"))
    {
        noise.persistence = std::max(noise.persistence, 0.0f);
        changed = true;
    }
    if (ImGui::DragFloat("Height Scale", &noise.heightScale, 0.01f, 0.0f, 1000.0f, "%.3f"))
    {
        noise.heightScale = std::max(noise.heightScale, 0.0f);
        changed = true;
    }
    if (ImGui::DragFloat("Height Offset", &noise.heightOffset, 0.01f, -1000.0f, 1000.0f, "%.3f"))
    {
        changed = true;
    }
    if (ImGui::Checkbox("Normalize", &noise.normalize))
    {
        changed = true;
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
    terrain.chunkResolution = 64u;
    terrain.Initialize(512u);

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
        case Asset::GenaAssetType::Material: return "Material";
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

    ImGui::TextDisabled("%s", label);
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

[[nodiscard]] bool UploadTerrainWeightmapsIfDirty(Render::Renderer& renderer,
                                                  Scene::TerrainComponent& terrain)
{
    Scene::EnsureTerrainSplatMaps(terrain);

    if (terrain.weightmaps.empty())
    {
        return false;
    }

    for (Scene::TerrainWeightmap& weightmap : terrain.weightmaps)
    {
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

        // Float upload path is not currently exposed by Renderer; use normalized RGBA8.
        std::vector<u8> pixels{};
        pixels.resize(texelCount * 4u);
        for (usize i = 0; i < texelCount; ++i)
        {
            const glm::vec4 weight = glm::clamp(weightmap.weights[i], glm::vec4(0.0f), glm::vec4(1.0f));
            pixels[i * 4u + 0u] = static_cast<u8>(std::lround(weight.x * 255.0f));
            pixels[i * 4u + 1u] = static_cast<u8>(std::lround(weight.y * 255.0f));
            pixels[i * 4u + 2u] = static_cast<u8>(std::lround(weight.z * 255.0f));
            pixels[i * 4u + 3u] = static_cast<u8>(std::lround(weight.w * 255.0f));
        }

        u32 textureIndex = 0u;
        if (!renderer.RegisterRuntimeTextureRgba8(
                Span<const u8>(pixels.data(), pixels.size()),
                width,
                width,
                textureIndex,
                false))
        {
            continue;
        }

        weightmap.gpuTexture = Asset::AssetHandleBase{textureIndex, 1u};
        weightmap.dirty = false;
    }

    return terrain.weightmaps[0].gpuTexture.IsValid();
}

void PrepareTerrainPaintDrawData(Scene::TerrainComponent& terrain,
                                 Runtime::MaterialResolver& materialResolver,
                                 Render::Renderer& renderer,
                                 Render::BindlessMeshDrawDesc& draw)
{
    Scene::EnsureTerrainSplatMaps(terrain);

    const u32 maxLayerCount = std::min(
        static_cast<u32>(Scene::TerrainComponent::MaxPaintLayers),
        Render::BindlessMeshDrawDesc::kMaxTerrainPaintLayers);
    u32 terrainLayerSpan = 0u;
    for (u32 layerIndex = 0; layerIndex < maxLayerCount; ++layerIndex)
    {
        if (terrain.paintLayerUsed[layerIndex])
        {
            terrainLayerSpan = layerIndex + 1u;
        }
    }

    draw.terrainPaintLayerCount = terrainLayerSpan;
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
        && !terrain.weightmaps.empty()
        && terrain.weightmaps[0].gpuTexture.IsValid())
    {
        draw.terrainSplatMapCount = 1u;
        draw.terrainSplatTextureIndices[0] = terrain.weightmaps[0].gpuTexture.index;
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
        if (!terrain.paintLayerUsed[layerIndex])
        {
            continue;
        }

        if (terrain.paintLayers[layerIndex].weightmapIndex != 0u
            || terrain.paintLayers[layerIndex].channelIndex != layerIndex)
        {
            GEN_LOG_WARN(
                kLogCategory,
                "[TerrainPaint] Unexpected layer mapping in draw prep. slot=%u weightmap=%u channel=%u (expected 0/%u).",
                layerIndex,
                terrain.paintLayers[layerIndex].weightmapIndex,
                terrain.paintLayers[layerIndex].channelIndex,
                layerIndex);
        }

        const Scene::TerrainMaterialLayer& layer = terrain.paintLayers[layerIndex];
        draw.terrainLayerTiling[layerIndex] = std::max(layer.tiling, 0.01f);
        if (!layer.visible)
        {
            continue;
        }

        // Keep unresolved but visible layers paint-visible via a flat fallback color.
        draw.terrainLayerBaseColors[layerIndex] = Vec4(1.0f, 1.0f, 1.0f, 1.0f);

        if (!layer.material.IsValid())
        {
            continue;
        }

        Scene::MaterialComponent layerMaterial{};
        if (!materialResolver.TryResolveMaterialAsset(layer.material, layerMaterial))
        {
            continue;
        }

        draw.terrainLayerBaseColors[layerIndex] = layerMaterial.baseColor;

        u32 albedoTextureIndex = layerMaterial.textureIndex;
        if (layerMaterial.albedoTextureAssetId.IsValid())
        {
            u32 resolvedAlbedo = 0u;
            if (materialResolver.TryResolveTextureIndex(layerMaterial.albedoTextureAssetId, renderer, resolvedAlbedo))
            {
                albedoTextureIndex = resolvedAlbedo;
            }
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
            draw.textureIndex = albedoTextureIndex;
            draw.uvTiling = Vec2(draw.terrainLayerTiling[layerIndex], draw.terrainLayerTiling[layerIndex]);
            draw.roughness = layerMaterial.roughness;
            draw.specular = layerMaterial.specular;
            draw.metallic = layerMaterial.metallic;
            assignedFallbackMaterial = true;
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
[[nodiscard]] static u64 BuildAssetKey(Asset::AssetID assetId)
{
    return assetId.high ^ (assetId.low + 0x9e3779b97f4a7c15ull + (assetId.high << 6ull) + (assetId.high >> 2ull));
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

    GEN_LOG_INFO(
        kLogCategory,
        "[StressMapDebug] Entity %u -> mesh %llu -> submesh %u -> material %u -> indexOffset %u -> indexCount %u",
        static_cast<unsigned int>(entity.index),
        static_cast<unsigned long long>(meshKey),
        static_cast<unsigned int>(subMeshIndex),
        static_cast<unsigned int>(materialIndex),
        static_cast<unsigned int>(indexOffset),
        static_cast<unsigned int>(indexCount));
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

    bool allSaved = true;
    std::vector<Asset::AssetID> savedControllerIds{};

    ECS::Query<ECS::Read<Scene::AnimatorComponent>> animatorQuery(registry);
    animatorQuery.ForEach([&](const Scene::AnimatorComponent& animator)
    {
        if (!animator.controllerAssetId.IsValid())
        {
            return;
        }

        for (const Asset::AssetID& savedId : savedControllerIds)
        {
            if (savedId == animator.controllerAssetId)
            {
                return;
            }
        }

        char sourcePath[1024] = {};
        if (!Scene::ResolveAnimatorSourcePath(assetDatabase,
                                              projectRoot,
                                              animator.controllerAssetId,
                                              sourcePath,
                                              sizeof(sourcePath)))
        {
            GEN_LOG_WARN(kLogCategory,
                         "[EditorApp] Failed to resolve animator source for controller %llu:%llu",
                         static_cast<unsigned long long>(animator.controllerAssetId.high),
                         static_cast<unsigned long long>(animator.controllerAssetId.low));
            allSaved = false;
            savedControllerIds.push_back(animator.controllerAssetId);
            return;
        }

        if (!Scene::SaveAnimatorToGanimator(sourcePath, animator))
        {
            GEN_LOG_WARN(kLogCategory,
                         "[EditorApp] Failed to save animator source asset: %s",
                         sourcePath);
            allSaved = false;
            savedControllerIds.push_back(animator.controllerAssetId);
            return;
        }

        GEN_LOG_INFO(kLogCategory,
                     "[EditorApp] Saved animator source asset: %s",
                     sourcePath);
        savedControllerIds.push_back(animator.controllerAssetId);
    });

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
                chunk.mesh = Asset::AssetHandleBase::Invalid();
                chunk.dirty = true;
            }
            for (Scene::TerrainWeightmap& weightmap : copy.weightmaps)
            {
                weightmap.gpuTexture = Asset::AssetHandleBase::Invalid();
                weightmap.dirty = true;
            }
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
            chunk.mesh = Asset::AssetHandleBase::Invalid();
            chunk.dirty = true;
        }
        for (Scene::TerrainWeightmap& weightmap : copy.weightmaps)
        {
            weightmap.gpuTexture = Asset::AssetHandleBase::Invalid();
            weightmap.dirty = true;
        }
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
        if (std::strcmp(key, "Hierarchy") == 0)                 { m_showHierarchyPanel = enabled; }
        else if (std::strcmp(key, "Inspector") == 0)            { m_showInspectorPanel = enabled; }
        else if (std::strcmp(key, "Viewport") == 0)             { m_showViewportPanel = enabled; }
        else if (std::strcmp(key, "Console") == 0)              { m_showConsolePanel = enabled; }
        else if (std::strcmp(key, "AssetBrowser") == 0)         { m_showAssetBrowserPanel = enabled; }
        else if (std::strcmp(key, "MaterialEditor") == 0)       { m_showMaterialEditorPanel = enabled; }
        else if (std::strcmp(key, "AnimationSystem") == 0)      { m_showAnimationSystemPanel = enabled; }
        else if (std::strcmp(key, "AnimationGraph") == 0)       { m_showAnimationSystemPanel = enabled; }
        else if (std::strcmp(key, "AnimatorStateMachine") == 0) { m_showAnimationSystemPanel = enabled; }
        else if (std::strcmp(key, "AnimatorBlendTree") == 0)    { m_showAnimationSystemPanel = enabled; }
        else if (std::strcmp(key, "Terrain") == 0)              { m_showTerrainPanel = enabled; }
        else if (std::strcmp(key, "Foliage") == 0)              { m_showFoliagePanel = enabled; }
        else if (std::strcmp(key, "RenderSettings") == 0)       { m_showRenderSettingsPanel = enabled; }
        else if (std::strcmp(key, "PostProcessSettings") == 0)  { m_showPostProcessSettingsPanel = enabled; }
        else if (std::strcmp(key, "ImportSettings") == 0)       { m_showImportSettingsPanel = enabled; }
        else if (std::strcmp(key, "Profiler") == 0)             { m_showProfilerPanel = enabled; }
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

    std::fprintf(file, "Hierarchy=%d\n", m_showHierarchyPanel ? 1 : 0);
    std::fprintf(file, "Inspector=%d\n", m_showInspectorPanel ? 1 : 0);
    std::fprintf(file, "Viewport=%d\n", m_showViewportPanel ? 1 : 0);
    std::fprintf(file, "Console=%d\n", m_showConsolePanel ? 1 : 0);
    std::fprintf(file, "AssetBrowser=%d\n", m_showAssetBrowserPanel ? 1 : 0);
    std::fprintf(file, "MaterialEditor=%d\n", m_showMaterialEditorPanel ? 1 : 0);
    std::fprintf(file, "AnimationSystem=%d\n", m_showAnimationSystemPanel ? 1 : 0);
    std::fprintf(file, "Terrain=%d\n", m_showTerrainPanel ? 1 : 0);
    std::fprintf(file, "Foliage=%d\n", m_showFoliagePanel ? 1 : 0);
    std::fprintf(file, "RenderSettings=%d\n", m_showRenderSettingsPanel ? 1 : 0);
    std::fprintf(file, "PostProcessSettings=%d\n", m_showPostProcessSettingsPanel ? 1 : 0);
    std::fprintf(file, "ImportSettings=%d\n", m_showImportSettingsPanel ? 1 : 0);
    std::fprintf(file, "Profiler=%d\n", m_showProfilerPanel ? 1 : 0);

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
                if (terrain.chunks.empty())
                {
                    SyncTerrainEntityPresentation(entity);
                }
            });

        Scene::TerrainRebuildResult terrainRebuildResult{};
        Scene::TerrainSystem terrainSystem(ctx.assetRegistry, ctx.systemAllocator);
        {
            ZoneScopedN("Editor/TerrainSystemUpdate");
            if (terrainSystem.Update(*ctx.registry, &terrainRebuildResult))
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

        m_gameplayWorld.TickUpdate(dtF);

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
                    m_state.viewportHovered,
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

        ECS::Query<ECS::Read<Scene::RenderSettingsComponent>> renderSettingsQuery(*ctx.registry);
        renderSettingsQuery.ForEach([&](const Scene::RenderSettingsComponent& settings)
            {
                enableFrustumCulling = settings.enableFrustumCulling;
                enableOcclusionCulling = settings.enableOcclusionCulling;
                windSettings.enabled = settings.enableWind;
                windSettings.freezeTime = settings.freezeWindTime;
                windSettings.speed = settings.windSpeed;
                windSettings.strength = settings.windStrength;
                windSettings.direction = settings.windDirection;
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

        ECS::Query<ECS::Read<Scene::MeshComponent>, ECS::Read<Scene::TransformComponent>> meshQuery(*ctx.registry);
        meshQuery.ForEachWithEntity(
            [this,
             &renderer,
             &cameraFrustum,
             hasCameraFrustum,
             enableFrustumCulling,
             &primitiveMeshCache,
             projectRootCStr,
             hasProjectRoot,
                 viewportWireframeDebug,
                 viewportEdgedFacesDebug](
                ECS::Entity entity,
                const Scene::MeshComponent& mesh,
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
                                                    Scene::TerrainComponent* terrainOverride = nullptr)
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

                    Render::BindlessMeshDrawDesc draw{};
                    draw.meshKey          = meshKey;
                    draw.vertexData       = meshView.vertexData;
                    draw.indexData        = meshView.indexData;
                    draw.vertexStride     = meshView.vertexStride;
                    draw.indexElementSize = meshView.indexElementSize;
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
                        if (viewportWireframeDebug)
                        {
                            subDraw.debugDrawMode = Render::BindlessMeshDrawDesc::DebugDrawMode::Wireframe;
                            subDraw.materialType = Render::BindlessMeshDrawDesc::MaterialType::Unlit;
                            subDraw.textureIndex = 0u;
                            subDraw.baseColor = Vec4(0.08f, 0.92f, 0.72f, 1.0f);
                            subDraw.roughness = 1.0f;
                            subDraw.metallic = 0.0f;
                            subDraw.alphaType = Render::BindlessMeshDrawDesc::AlphaType::Opaque;
                        }
                        else if (viewportEdgedFacesDebug && isTerrainDebugDraw)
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

                            if (subMesh.materialIndex < mesh.materialSlots.size())
                            {
                                slotMaterialAssetId = mesh.materialSlots[subMesh.materialIndex];
                            }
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
                            PrepareTerrainPaintDrawData(
                                *terrainOverride,
                                m_materialResolver,
                                renderer,
                                subDraw);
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
                        renderer.SubmitBindlessMeshDraw(subDraw);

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
                if (terrain != nullptr)
                {
                    ZoneScopedN("Editor/TerrainSubmitChunks");
                    u32 validChunkCount = 0u;
                    for (const Scene::TerrainChunk& chunk : terrain->chunks)
                    {
                        if (!chunk.mesh.IsValid())
                        {
                            continue;
                        }

                        ++validChunkCount;
                        const AABB chunkLocalBounds = GetTerrainChunkLocalBounds(*terrain, chunk);
                        submitResolvedMeshHandle(chunk.mesh, false, Asset::AssetID::Invalid(), &chunkLocalBounds, terrain);
                    }
                    TracyPlot("Editor/Terrain/SubmittedChunks", static_cast<int64_t>(validChunkCount));
                    TracyPlot(
                        "Editor/Terrain/PendingChunks",
                        static_cast<int64_t>(terrain->pendingChunkRebuildCount));

                    return;
                }

                Asset::AssetHandleBase handle = Asset::AssetHandleBase::Invalid();
                const bool usingBuiltInPrimitiveMesh = !mesh.meshAssetId.IsValid();

                if (mesh.meshAssetId.IsValid())
                {
                    if (m_assetManager == nullptr)
                    {
                        return;
                    }

                    const auto runtimeHandle = m_assetManager->GetAsset<Asset::GenaRuntimeAssetTag>(
                        mesh.meshAssetId);
                    handle = runtimeHandle.ToBase();
                }
                else
                {
                    handle = GetPrimitiveMeshHandle(*m_ctx, mesh.geometryType);
                }

                submitResolvedMeshHandle(handle, usingBuiltInPrimitiveMesh, mesh.meshAssetId);
            });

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
            if (ctx.registry != nullptr)
            {
                // PERF: Use pre-cached string instead of m_ProjectRoot.string().
                const char* projectRootPath = m_cachedProjectRootStr.c_str();
                if (m_showHierarchyPanel)
                {
                    m_hierarchyPanel.Draw(m_state, *m_ctx, m_undoRedo, &m_showHierarchyPanel);
                    if (m_hierarchyPanel.ConsumeCreatePrefabRequest())
                    {
                        static_cast<void>(CreatePrefabFromSelectedEntity(m_ProjectAssetsRoot / "Prefabs"));
                    }
                }
                if (m_showInspectorPanel)
                {
                    m_inspectorPanel.Draw(
                        m_state,
                        *ctx.registry,
                        m_undoRedo,
                        m_assetDatabase,
                        projectRootPath,
                        &m_materialEditorPanel,
                        &m_showMaterialEditorPanel,
                        &m_showInspectorPanel);
                }
                if (m_showMaterialEditorPanel)
                {
                    m_materialEditorPanel.Draw(
                        m_state,
                        *ctx.registry,
                        m_undoRedo,
                        m_assetDatabase,
                        projectRootPath,
                        &m_showMaterialEditorPanel);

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
                if (m_showAnimationSystemPanel)
                {
                    if (ImGui::Begin(kAnimationSystemWindowName, &m_showAnimationSystemPanel))
                    {
                        m_animationGraphPanel.DrawContent(m_state, *ctx.registry, m_assetDatabase);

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
                                m_animatorBlendTreePanel.DrawContent(m_state, *ctx.registry, m_assetDatabase);
                            }
                        }
                    }
                    ImGui::End();
                }
                if (m_showTerrainPanel)
                {
                    DrawTerrainPanel();
                }
                if (m_showFoliagePanel)
                {
                    ImGui::Begin(kFoliageWindowName, &m_showFoliagePanel);
                    ImGui::End();
                }
                if (m_showRenderSettingsPanel)
                {
                    if (m_renderSettingsPanel.Draw(*ctx.registry, &m_showRenderSettingsPanel))
                    {
                        SaveEditorSettings();
                    }
                }
                if (m_showPostProcessSettingsPanel)
                {
                    if (m_postProcessSettingsPanel.Draw(*ctx.registry, &m_showPostProcessSettingsPanel))
                    {
                        SaveEditorSettings();
                    }
                }
            }

            if (m_showViewportPanel)
            {
                m_viewportPanel.Draw(
                    m_state,
                    renderer,
                    *m_ctx,
                    m_assetManager,
                    m_camera,
                    m_viewportDebugView,
                    m_activeToolbarTool == EditorToolbarTool::Selection,
                    m_selectionSystem,
                    m_preferences,
                    m_gizmoRenderer,
                    activeRenderCameraViewProjection,
                    m_gizmos,
                    m_subMeshProxyStore,
                    m_undoRedo,
                    &m_showViewportPanel);

                if (ctx.registry != nullptr)
                {
                    m_gizmoRenderer.Draw(*ctx.registry, activeRenderCameraViewProjection, m_state);
                }
            }
            else
            {
                m_state.viewportHovered = false;
                m_state.viewportFocused = false;
            }

            if (m_activeToolbarTool == EditorToolbarTool::Terrain && !m_showTerrainPanel)
            {
                SetActiveToolbarTool(EditorToolbarTool::Selection);
            }
            else if (m_activeToolbarTool == EditorToolbarTool::Foliage && !m_showFoliagePanel)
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

            if (m_showConsolePanel)
            {
                m_consolePanel.Draw(&m_showConsolePanel);
            }

            if (m_showProfilerPanel)
            {
                m_profilerPanel.Draw(ctx, &m_showProfilerPanel);
            }

            // ── Asset browser & import settings panels ──────────────────────────
            if (m_showAssetBrowserPanel)
            {
                m_assetBrowserPanel.Draw(
                    m_state,
                    *m_ctx,
                    m_assetImporter,
                    m_fileWatcher,
                    &m_showAssetBrowserPanel);

                if (m_assetBrowserPanel.ConsumeOpenMaterialEditorRequest())
                {
                    StringView selectedMaterialPath = m_assetBrowserPanel.GetSelectedAssetPath();
                    static_cast<void>(m_materialEditorPanel.OpenMaterialAssetFromPath(
                        selectedMaterialPath.Data(),
                        m_cachedProjectRootStr.c_str()));
                    m_showMaterialEditorPanel = true;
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
                    m_showAnimationSystemPanel = true;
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
                        m_showImportSettingsPanel = true;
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
            if (m_showImportSettingsPanel)
            {
                static_cast<void>(m_importSettingsPanel.Draw(m_assetImporter, &m_showImportSettingsPanel));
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
    ECS::Query<ECS::Read<Scene::TransformComponent>, ECS::Write<Physics::ColliderComponent>> colliderQuery(registry);
    colliderQuery.ForEachWithEntity([&](ECS::Entity entity,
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
        ImGui::MenuItem(kHierarchyWindowName, nullptr, &m_showHierarchyPanel);
        ImGui::MenuItem(kInspectorWindowName, nullptr, &m_showInspectorPanel);
        ImGui::MenuItem(kViewportWindowName, nullptr, &m_showViewportPanel);
        ImGui::MenuItem(kConsoleWindowName, nullptr, &m_showConsolePanel);
        ImGui::MenuItem(kAssetBrowserWindowName, nullptr, &m_showAssetBrowserPanel);
        ImGui::MenuItem(kMaterialEditorWindowName, nullptr, &m_showMaterialEditorPanel);
        ImGui::MenuItem(kAnimationSystemWindowName, nullptr, &m_showAnimationSystemPanel);
        if (ImGui::MenuItem(kTerrainWindowName, nullptr, &m_showTerrainPanel)
            && !m_showTerrainPanel
            && m_activeToolbarTool == EditorToolbarTool::Terrain)
        {
            SetActiveToolbarTool(EditorToolbarTool::Selection);
        }
        if (ImGui::MenuItem(kFoliageWindowName, nullptr, &m_showFoliagePanel)
            && !m_showFoliagePanel
            && m_activeToolbarTool == EditorToolbarTool::Foliage)
        {
            SetActiveToolbarTool(EditorToolbarTool::Selection);
        }
        ImGui::MenuItem(kRenderSettingsWindowName, nullptr, &m_showRenderSettingsPanel);
        ImGui::MenuItem(kPostProcessSettingsWindowName, nullptr, &m_showPostProcessSettingsPanel);
        ImGui::MenuItem(kImportSettingsWindowName, nullptr, &m_showImportSettingsPanel);
        ImGui::MenuItem(kProfilerWindowName, nullptr, &m_showProfilerPanel);

        ImGui::Separator();
        if (ImGui::BeginMenu("Debug Views"))
        {
            ImGui::TextDisabled("Viewport Buffer Preview");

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
            ImGui::TextDisabled("Selection Debug");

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
            m_showTerrainPanel = false;
            m_showFoliagePanel = false;
            break;
        case EditorToolbarTool::Terrain:
            m_showTerrainPanel = true;
            m_showFoliagePanel = false;
            break;
        case EditorToolbarTool::Foliage:
            m_showTerrainPanel = false;
            m_showFoliagePanel = true;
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
    return registry.IsAlive(m_state.selectedEntity)
        && (registry.HasComponent<Scene::TerrainComponent>(m_state.selectedEntity)
            || IsTerrainPatchEntity(registry, m_state.selectedEntity));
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
    if (!ImGui::Begin(kTerrainWindowName, &m_showTerrainPanel))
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

    const float availableWidth = ImGui::GetContentRegionAvail().x;
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const float tabWidth = (availableWidth - spacing) * 0.5f;
    const auto drawModeTab = [&](const char* label, TerrainCreationState::Mode mode)
    {
        const bool selected = (m_terrainCreationState.mode == mode);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(12.0f, 10.0f));
        if (selected)
        {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.17f, 0.46f, 0.27f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.22f, 0.54f, 0.31f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.14f, 0.40f, 0.24f, 1.0f));
        }

        if (ImGui::Button(label, ImVec2(tabWidth, 0.0f)))
        {
            m_terrainCreationState.mode = mode;
        }

        if (selected)
        {
            ImGui::PopStyleColor(3);
        }
        ImGui::PopStyleVar();
    };

    drawModeTab("Create New", TerrainCreationState::Mode::CreateNew);
    ImGui::SameLine();
    drawModeTab("Import Data", TerrainCreationState::Mode::ImportData);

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

    if (const auto* name = registry.TryGetComponent<Scene::NameComponent>(terrainEntity))
    {
        ImGui::TextDisabled("Selected Terrain");
        ImGui::TextUnformatted(name->name);
    }
    ImGui::TextWrapped("The terrain transform origin stays pinned to the lower-left terrain corner, so the gizmo origin and world-space footprint start at the same point.");
    ImGui::Spacing();

    const float availableWidth = ImGui::GetContentRegionAvail().x;
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const float tabWidth = (availableWidth - spacing * 2.0f) / 3.0f;
    const auto drawTabButton = [&](const char* label, TerrainEditorState::Tab tab)
    {
        const bool selected = (m_terrainEditorState.activeTab == tab);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(12.0f, 10.0f));
        if (selected)
        {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.17f, 0.46f, 0.27f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.22f, 0.54f, 0.31f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.14f, 0.40f, 0.24f, 1.0f));
        }

        if (ImGui::Button(label, ImVec2(tabWidth, 0.0f)))
        {
            m_terrainEditorState.activeTab = tab;
        }

        if (selected)
        {
            ImGui::PopStyleColor(3);
        }
        ImGui::PopStyleVar();
    };

    drawTabButton("Build", TerrainEditorState::Tab::Build);
    ImGui::SameLine();
    drawTabButton("Paint", TerrainEditorState::Tab::Paint);
    ImGui::SameLine();
    drawTabButton("Manage", TerrainEditorState::Tab::Manage);

    ImGui::Spacing();
    ImGui::Separator();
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
    if (ImGui::CollapsingHeader("Tool Selection", ImGuiTreeNodeFlags_DefaultOpen))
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
    }

    if (ImGui::CollapsingHeader("Brush Settings", ImGuiTreeNodeFlags_DefaultOpen))
    {
        DrawBrushSettings();
    }

    if (ImGui::CollapsingHeader("Tool Settings", ImGuiTreeNodeFlags_DefaultOpen))
    {
        switch (m_terrainEditorState.buildTool)
        {
            case TerrainBuildTool::Sculpt:
                if (ImGui::BeginCombo("Direction", GetTerrainSculptDirectionLabel(m_terrainEditorState.sculptDirection)))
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
                ImGui::Checkbox("Use Invert Shortcut (Shift)", &m_terrainEditorState.useInvertShortcut);
                break;
            case TerrainBuildTool::Smooth:
                ImGui::InputInt("Iterations", &m_terrainEditorState.smoothIterations);
                m_terrainEditorState.smoothIterations = std::max(m_terrainEditorState.smoothIterations, 1);
                break;
            case TerrainBuildTool::Flatten:
                if (ImGui::BeginCombo("Flatten Source", GetTerrainFlattenTargetModeLabel(m_terrainEditorState.flattenTargetMode)))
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
                    ImGui::DragFloat("Target Height", &m_terrainEditorState.flattenTargetHeight, 0.1f, -100000.0f, 100000.0f, "%.2f");
                }
                if (ImGui::BeginCombo("Mode", GetTerrainFlattenModeLabel(m_terrainEditorState.flattenMode)))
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
                break;
            case TerrainBuildTool::Noise:
            {
                ImGui::DragFloat("Noise Scale", &m_terrainEditorState.noiseScale, 0.25f, 0.01f, 100000.0f, "%.2f");
                ImGui::DragFloat("Noise Strength", &m_terrainEditorState.noiseStrength, 0.25f, 0.0f, 100000.0f, "%.2f");
                if (ImGui::BeginCombo("Noise Mode", GetTerrainNoiseModeLabel(m_terrainEditorState.noiseMode)))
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
                int noiseSeed = static_cast<int>(m_terrainEditorState.noiseSeed);
                if (ImGui::InputInt("Seed", &noiseSeed))
                {
                    m_terrainEditorState.noiseSeed = static_cast<u32>(std::max(noiseSeed, 0));
                }
                break;
            }
            default:
                break;
        }
    }

    if (ImGui::CollapsingHeader("Preview", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::Checkbox("Show Chunk Bounds", &m_terrainEditorState.showChunkBoundsDebug);
        ImGui::Checkbox("Show Hit Point", &m_terrainEditorState.showHitPointDebug);
        ImGui::Checkbox("Show Surface Normal", &m_terrainEditorState.showSurfaceNormalDebug);

        if (m_terrainBrushPreview.visible && m_terrainBrushHitValid)
        {
            ImGui::Text("Hovered Sample: %u, %u", m_terrainBrushSampleX, m_terrainBrushSampleZ);
            ImGui::Text("Chunk: %u, %u", m_terrainBrushChunkX, m_terrainBrushChunkZ);
            ImGui::Text("Hit Distance: %.2f m", m_terrainBrushHitDistance);
            ImGui::TextDisabled("Brush preview follows the hovered terrain surface for the active %s tool.", GetTerrainBuildToolLabel(m_terrainEditorState.buildTool));
        }
        else
        {
            ImGui::TextDisabled("Hover the selected terrain in the viewport to preview the active brush.");
            ImGui::TextDisabled("Preview hides while right mouse look is active.");
        }

        ImGui::TextDisabled("Terrain interaction targets %u x %u height samples.", terrain.heightResolution, terrain.heightResolution);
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

    if (ImGui::CollapsingHeader("Brush Parameters", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::DragFloat("Brush Size", &m_terrainEditorState.brushSize, 0.25f, 0.1f, 100000.0f, "%.2f");
        m_terrainEditorState.brushSize = std::max(m_terrainEditorState.brushSize, 0.1f);
        ImGui::SliderFloat("Brush Strength", &m_terrainEditorState.brushStrength, 0.0f, 1.0f, "%.2f");

        if (ImGui::BeginCombo("Brush Falloff", GetTerrainBrushFalloffLabel(m_terrainEditorState.brushFalloff)))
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

        if (ImGui::BeginCombo("Brush Shape", GetTerrainBrushShapeLabel(m_terrainEditorState.brushShape)))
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

        if (terrain.selectedPaintLayer >= 0
            && static_cast<u32>(terrain.selectedPaintLayer) < Scene::kMaxTerrainPaintLayers
            && terrain.paintLayerUsed[static_cast<usize>(terrain.selectedPaintLayer)])
        {
            const Scene::TerrainMaterialLayer& selectedLayer = terrain.paintLayers[static_cast<usize>(terrain.selectedPaintLayer)];
            ImGui::Text("Selected Layer: %s", selectedLayer.name.c_str());
        }
        else
        {
            ImGui::TextDisabled("Selected Layer: None");
        }
    }

    if (ImGui::CollapsingHeader("Selected Layer Parameters", ImGuiTreeNodeFlags_DefaultOpen))
    {
        const int selectedLayerIndex = terrain.selectedPaintLayer;
        if (selectedLayerIndex >= 0
            && static_cast<u32>(selectedLayerIndex) < Scene::kMaxTerrainPaintLayers
            && terrain.paintLayerUsed[static_cast<usize>(selectedLayerIndex)])
        {
            Scene::TerrainMaterialLayer& layer = terrain.paintLayers[static_cast<usize>(selectedLayerIndex)];

            char nameBuffer[128] = {};
            std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", layer.name.c_str());
            if (ImGui::InputText("Name", nameBuffer, sizeof(nameBuffer)))
            {
                layer.name = nameBuffer[0] != '\0' ? nameBuffer : "Layer";
                changed = true;
            }

            char materialPopupId[64] = {};
            std::snprintf(materialPopupId, sizeof(materialPopupId), "PickTerrainPaintMaterial%d", selectedLayerIndex);
            changed |= DrawTerrainAssetPicker("Material", materialPopupId, m_assetDatabase, Asset::GenaAssetType::Material, layer.material);
            changed |= ImGui::Checkbox("Visible", &layer.visible);
            changed |= ImGui::Checkbox("Locked", &layer.locked);
        }
        else
        {
            ImGui::TextDisabled("No paint layer selected.");
        }
    }

    if (ImGui::CollapsingHeader("Paint Layers", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::TextDisabled("%u / %u slots used", activeLayerCount, Scene::kMaxTerrainPaintLayers);

        if (ImGui::BeginChild("TerrainPaintLayersScroll", ImVec2(0.0f, 260.0f), true))
        {
            bool removedLayer = false;
            for (u32 layerIndex = 0; layerIndex < Scene::kMaxTerrainPaintLayers; ++layerIndex)
            {
                const bool slotUsed = terrain.paintLayerUsed[layerIndex];
                Scene::TerrainMaterialLayer& layer = terrain.paintLayers[layerIndex];
                const bool selected = terrain.selectedPaintLayer == static_cast<int>(layerIndex);

                ImGui::PushID(static_cast<int>(layerIndex));
                if (selected)
                {
                    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.13f, 0.27f, 0.18f, 1.0f));
                    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.28f, 0.63f, 0.38f, 1.0f));
                }

                if (ImGui::BeginChild("LayerRow", ImVec2(0.0f, 78.0f), true))
                {
                    char materialName[128] = "None";
                    if (slotUsed && m_assetDatabase != nullptr && layer.material.IsValid())
                    {
                        if (const Asset::AssetDescriptor* materialDescriptor = m_assetDatabase->FindByID(layer.material))
                        {
                            std::snprintf(materialName, sizeof(materialName), "%s", materialDescriptor->sourcePath);
                        }
                    }

                    ImGui::Text("Slot %u (%s)", layerIndex + 1u, kLayerChannelLabels[layerIndex]);
                    ImGui::Text("Layer: %s", slotUsed ? layer.name.c_str() : "Empty");
                    ImGui::Text("Material: %s", slotUsed ? materialName : "None");
                    if (slotUsed)
                    {
                        const u32 debugChannel = std::min(layer.channelIndex, Scene::kMaxTerrainPaintLayers - 1u);
                        ImGui::Text("Weightmap %u | Channel %s", layer.weightmapIndex, kLayerChannelLabels[debugChannel]);
                    }
                    else
                    {
                        ImGui::TextDisabled("Weightmap -- | Channel --");
                    }

                    if (!slotUsed)
                    {
                        ImGui::BeginDisabled();
                    }
                    if (ImGui::Checkbox("Visible", &layer.visible))
                    {
                        changed = true;
                    }
                    ImGui::SameLine();
                    if (ImGui::Checkbox("Locked", &layer.locked))
                    {
                        changed = true;
                    }
                    if (!slotUsed)
                    {
                        ImGui::EndDisabled();
                    }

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

                    const bool canRemove = slotUsed && !(layerIndex == 0u && activeLayerCount > 1u);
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

                if (selected)
                {
                    ImGui::PopStyleColor(2);
                }
                ImGui::PopID();

                if (removedLayer)
                {
                    break;
                }
            }
        }
        ImGui::EndChild();
    }

    if (ImGui::CollapsingHeader("Add Layer", ImGuiTreeNodeFlags_DefaultOpen))
    {
        static char s_newLayerName[128] = "Layer";
        static Asset::AssetID s_newMaterial = Asset::AssetID::Invalid();
        ImGui::InputText("Layer Name", s_newLayerName, sizeof(s_newLayerName));
        static_cast<void>(DrawTerrainAssetPicker("Material", "PickTerrainAddPaintMaterial", m_assetDatabase, Asset::GenaAssetType::Material, s_newMaterial));

        const bool canAddLayer = activeLayerCount < Scene::kMaxTerrainPaintLayers && terrain.splatMapResolution > 0u;
        if (!canAddLayer)
        {
            ImGui::BeginDisabled();
        }
        if (ImGui::Button("Add Layer", ImVec2(-1.0f, 0.0f)))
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
        if (!canAddLayer)
        {
            ImGui::EndDisabled();
            ImGui::TextDisabled("Terrain paint supports up to %u layers.", Scene::kMaxTerrainPaintLayers);
        }
    }

    if (ImGui::CollapsingHeader("Debug Tools"))
    {
        const int selectedLayerIndex = terrain.selectedPaintLayer;
        const bool hasSelectedLayer = selectedLayerIndex >= 0
            && static_cast<u32>(selectedLayerIndex) < Scene::kMaxTerrainPaintLayers
            && terrain.paintLayerUsed[static_cast<usize>(selectedLayerIndex)];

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

        static bool s_showSelectedLayerWeightPreview = false;
        ImGui::Checkbox("Preview Selected Layer Weightmap", &s_showSelectedLayerWeightPreview);
        if (s_showSelectedLayerWeightPreview && hasSelectedLayer && !terrain.weightmaps.empty())
        {
            const Scene::TerrainWeightmap& weightmap = terrain.weightmaps[0];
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

                            const f32 value = std::clamp(readChannel(weightmap.weights[srcIndex], channel), 0.0f, 1.0f);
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

    if (ImGui::CollapsingHeader("General", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::TextDisabled("Terrain Type");
        ImGui::TextUnformatted(GetTerrainTypeLabel(terrain.type));
        ImGui::Spacing();

        const bool materialChanged = DrawTerrainMaterialAssetPicker(m_assetDatabase, terrain.material);
        if (materialChanged)
        {
            terrain.SetMaterial(terrain.material);
            changed = true;
        }

        f32 width = terrain.width;
        f32 length = terrain.length;
        f32 maxHeight = terrain.maxHeight;
        const bool dimensionsChanged =
            ImGui::DragFloat("Width", &width, 1.0f, 1.0f, 100000.0f, "%.1f")
            | ImGui::DragFloat("Length", &length, 1.0f, 1.0f, 100000.0f, "%.1f")
            | ImGui::DragFloat("Max Height", &maxHeight, 1.0f, 1.0f, 100000.0f, "%.1f");
        if (dimensionsChanged)
        {
            terrain.SetDimensions(width, length, maxHeight);
            changed = true;
        }
    }

    if (ImGui::CollapsingHeader("Resolution", ImGuiTreeNodeFlags_DefaultOpen))
    {
        int heightResolution = static_cast<int>(terrain.heightResolution);
        int detailResolution = static_cast<int>(terrain.detailResolution);
        const bool heightResolutionChanged = ImGui::InputInt("Height Resolution", &heightResolution);
        const bool detailResolutionChanged = ImGui::InputInt("Detail Resolution", &detailResolution);
        heightResolution = std::max(heightResolution, 2);
        detailResolution = std::max(detailResolution, 1);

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

        ImGui::TextDisabled("Height Samples: %u", terrain.GetSampleCount());
    }

    if (ImGui::CollapsingHeader("LOD", ImGuiTreeNodeFlags_DefaultOpen))
    {
        f32 lodDistance = terrain.lodDistance;
        if (ImGui::DragFloat("LOD Distance", &lodDistance, 1.0f, 1.0f, 100000.0f, "%.1f"))
        {
            terrain.SetLodDistance(lodDistance);
            changed = true;
        }
        ImGui::TextDisabled("Additional terrain LOD controls will land here.");
    }

    if (ImGui::CollapsingHeader("Heightmap", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::Checkbox("Flip X", &m_terrainEditorState.heightmapFlipX);
        ImGui::Checkbox("Flip Z", &m_terrainEditorState.heightmapFlipZ);
        ImGui::Checkbox("Invert", &m_terrainEditorState.heightmapInvert);
        ImGui::Checkbox("Normalize Import", &m_terrainEditorState.heightmapImportNormalize);
        ImGui::Checkbox("Normalize Export", &m_terrainEditorState.heightmapExportNormalize);
        ImGui::DragFloat("Import Height Scale", &m_terrainEditorState.heightmapImportScale, 0.01f, 0.0f, 1000.0f, "%.3f");
        ImGui::DragFloat("Import Height Offset", &m_terrainEditorState.heightmapImportOffset, 0.01f, -1000.0f, 1000.0f, "%.3f");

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
    }

    if (ImGui::CollapsingHeader("Noise Heightmap", ImGuiTreeNodeFlags_DefaultOpen))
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
        ImGui::TextDisabled("Generation runs only when applied; chunk rebuilds stay budgeted by Auto Rebuild.");
    }

    if (ImGui::CollapsingHeader("Actions", ImGuiTreeNodeFlags_DefaultOpen))
    {
        bool autoRebuild = terrain.autoRebuild;
        if (ImGui::Checkbox("Auto Rebuild", &autoRebuild))
        {
            terrain.autoRebuild = autoRebuild;
            changed = true;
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
                            if (chunk.mesh.IsValid())
                            {
                                m_ctx->renderer->InvalidateBindlessMeshResident(BuildMeshKey(chunk.mesh));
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
    }

    if (changed)
    {
        SyncTerrainEntityPresentation(terrainEntity);
        m_state.sceneDirty = true;
    }
}

void EditorApp::DrawBrushSettings()
{
    ImGui::DragFloat("Brush Size", &m_terrainEditorState.brushSize, 0.25f, 0.1f, 100000.0f, "%.2f");
    m_terrainEditorState.brushSize = std::max(m_terrainEditorState.brushSize, 0.1f);
    ImGui::SliderFloat("Brush Strength", &m_terrainEditorState.brushStrength, 0.0f, 1.0f, "%.2f");

    if (ImGui::BeginCombo("Brush Type", GetTerrainBrushShapeLabel(m_terrainEditorState.brushShape)))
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

    if (ImGui::BeginCombo("Brush Falloff", GetTerrainBrushFalloffLabel(m_terrainEditorState.brushFalloff)))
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

    if (m_terrainEditorState.brushShape == TerrainBrushShape::AlphaTexture)
    {
        ImGui::TextDisabled("Alpha texture brush masks are reserved for a future terrain painting pass.");
    }
}

void EditorApp::DrawCreateNewTerrainUI()
{
    TerrainCreationState& state = m_terrainCreationState;

    if (ImGui::CollapsingHeader("General", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::TextDisabled("Terrain Type");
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
        ImGui::TextDisabled("Terrain Dimensions");
        ImGui::DragFloat("Width (m)", &state.width, 1.0f, 1.0f, 100000.0f, "%.1f");
        ImGui::DragFloat("Length (m)", &state.length, 1.0f, 1.0f, 100000.0f, "%.1f");

        ImGui::Spacing();
        ImGui::TextDisabled("Resolution");
        ImGui::InputInt("Height Resolution", &state.heightResolution);
        state.heightResolution = std::max(state.heightResolution, 2);
        ImGui::InputInt("Detail Resolution", &state.detailResolution);
        state.detailResolution = std::max(state.detailResolution, 1);

        ImGui::Spacing();
        ImGui::TextDisabled("Type-Specific Settings");
        switch (state.terrainType)
        {
            case Scene::TerrainType::Static:
                ImGui::DragFloat("Max Height", &state.maxHeight, 1.0f, 1.0f, 100000.0f, "%.1f");
                ImGui::DragFloat("LOD Distance", &state.lodDistance, 1.0f, 1.0f, 100000.0f, "%.1f");
                ImGui::InputInt("Chunk Resolution", &state.chunkResolution);
                state.chunkResolution = std::max(state.chunkResolution, 2);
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
        ImGui::TextDisabled("Enter positive dimensions and type-specific settings to enable terrain creation.");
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
        ImGui::TextDisabled("Import Source");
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
        ImGui::TextDisabled("Supported formats: PNG, JPG, BMP, TGA");

        ImGui::Spacing();
        ImGui::TextDisabled("Import Settings");
        ImGui::DragFloat("Width", &state.width, 1.0f, 1.0f, 100000.0f, "%.1f");
        ImGui::DragFloat("Length", &state.length, 1.0f, 1.0f, 100000.0f, "%.1f");
        ImGui::DragFloat("Max Height", &state.maxHeight, 1.0f, 1.0f, 100000.0f, "%.1f");
        ImGui::InputInt("Height Resolution", &state.heightResolution);
        state.heightResolution = std::max(state.heightResolution, 2);
        ImGui::InputInt("Detail Resolution", &state.detailResolution);
        state.detailResolution = std::max(state.detailResolution, 1);
        ImGui::InputInt("Chunk Resolution", &state.chunkResolution);
        state.chunkResolution = std::max(state.chunkResolution, 2);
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
        ImGui::TextDisabled("Select a supported heightmap and enter positive dimensions to enable import.");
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
    ImGui::TextDisabled("Footprint: %s", dimensionLabel);
    ImGui::TextDisabled("Origin: terrain corner aligns to the entity transform origin.");
    if (state.mode == TerrainCreationState::Mode::ImportData)
    {
        ImGui::TextDisabled(state.heightmapPath.empty()
            ? "Heightmap preview placeholder shown as viewport bounds."
            : "Selected heightmap uses viewport bounds placeholder preview.");
    }
    else
    {
        ImGui::TextDisabled("Static terrain preview is drawn in the viewport as a placeholder plane.");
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

    renderer.SubmitEditorWireDraw(Render::EditorWireDrawDesc{
        .primitive = Render::EditorWirePrimitive::TerrainBrush,
        .transform = Mat4x4::TRS(previewPosition, previewRotation, Vec3(outerRadius, 1.0f, outerRadius)),
        .color = Vec3(0.98f, 0.84f, 0.30f),
    });

    renderer.SubmitEditorWireDraw(Render::EditorWireDrawDesc{
        .primitive = Render::EditorWirePrimitive::TerrainBrush,
        .transform = Mat4x4::TRS(previewPosition + previewNormal * 0.01f, previewRotation, Vec3(innerRadius, 1.0f, innerRadius)),
        .color = Vec3(0.38f, 0.92f, 0.55f),
    });

    renderer.SubmitEditorWireDraw(Render::EditorWireDrawDesc{
        .primitive = Render::EditorWirePrimitive::Sphere,
        .transform = Mat4x4::TRS(previewPosition + previewNormal * 0.015f, Quat::Identity(), Vec3(std::max(outerRadius * 0.05f, 0.05f))),
        .color = Vec3(0.96f, 0.96f, 0.98f),
    });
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

    if (!m_showTerrainPanel
        || m_activeToolbarTool != EditorToolbarTool::Terrain
        || m_state.mode != EditorMode::Edit)
    {
        CancelTerrainBrushStroke();
        return;
    }

    if (IsTerrainEntitySelected())
    {
        if ((m_terrainEditorState.activeTab != TerrainEditorState::Tab::Build
                && m_terrainEditorState.activeTab != TerrainEditorState::Tab::Paint)
            || !m_state.selectedEntity.IsValid())
        {
            CancelTerrainBrushStroke();
            return;
        }

        ECS::Registry& registry = *m_ctx->registry;
        Scene::TerrainComponent* terrain = registry.TryGetComponent<Scene::TerrainComponent>(m_state.selectedEntity);
        Scene::TransformComponent* transform = registry.TryGetComponent<Scene::TransformComponent>(m_state.selectedEntity);
        if (terrain == nullptr || transform == nullptr)
        {
            CancelTerrainBrushStroke();
            return;
        }

        const bool mouseCaptured = (m_ctx->platform != nullptr)
            && (m_ctx->platform->GetWindow().GetMouseCaptureMode() == Platform::Window::MouseCaptureMode::Captured);
        if (mouseCaptured || input.IsMouseButtonDown(Platform::MouseButton::Right) || !m_showViewportPanel)
        {
            return;
        }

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

        const Scene::TerrainRaycastHit hit = Scene::RaycastTerrain(*terrain, transform->worldMatrix, terrainRay);
        if (!hit.hit)
        {
            return;
        }

        m_terrainBrushPreview.visible = true;
        m_terrainBrushPreview.position = hit.worldPosition;
        m_terrainBrushPreview.normal = hit.normal;
        m_terrainBrushPreview.radius = std::max(m_terrainEditorState.brushSize, 0.1f);
        m_terrainBrushPreview.strength = std::clamp(m_terrainEditorState.brushStrength, 0.0f, 1.0f);
        m_terrainBrushHitValid = true;
        m_terrainBrushSampleX = hit.sampleX;
        m_terrainBrushSampleZ = hit.sampleZ;
        m_terrainBrushHitDistance = hit.distance;
        if (hit.chunk != nullptr)
        {
            m_terrainBrushChunkX = hit.chunk->chunkX;
            m_terrainBrushChunkZ = hit.chunk->chunkZ;
        }
        else
        {
            m_terrainBrushChunkX = 0u;
            m_terrainBrushChunkZ = 0u;
        }

        RenderTerrainBrushPreview(m_terrainBrushPreview);

        if (m_terrainEditorState.activeTab == TerrainEditorState::Tab::Build
            && input.IsMouseButtonPressed(Platform::MouseButton::Left)
            && TerrainBrushCanModifySamples(
                m_terrainEditorState.buildTool,
                m_terrainEditorState.brushStrength,
                m_terrainEditorState.noiseStrength,
                deltaTime))
        {
            BeginTerrainBrushStroke(m_state.selectedEntity);
        }

        if (m_terrainEditorState.activeTab == TerrainEditorState::Tab::Paint
            && input.IsMouseButtonPressed(Platform::MouseButton::Left)
            && TerrainPaintCanModifySplat(*terrain, m_terrainEditorState.brushStrength))
        {
            BeginTerrainBrushStroke(m_state.selectedEntity);
        }

        if (m_terrainEditorState.activeTab == TerrainEditorState::Tab::Build
            && (m_state.viewportHovered || m_terrainBrushStrokeState.active)
            && input.IsMouseButtonDown(Platform::MouseButton::Left)
            && TerrainBrushCanModifySamples(
                m_terrainEditorState.buildTool,
                m_terrainEditorState.brushStrength,
                m_terrainEditorState.noiseStrength,
                deltaTime))
        {
            const Vec3 localHitPosition = transform->worldMatrix.Inverse().TransformPoint(hit.worldPosition);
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
                    m_terrainBrushStrokeState.flattenSampleHeight = terrain->GetWorldHeight(hit.sampleX, hit.sampleZ);
                    m_terrainBrushStrokeState.hasFlattenSampleHeight = true;
                }
                flattenTargetHeight = m_terrainBrushStrokeState.flattenSampleHeight;
            }

            Scene::TerrainBrushContext brushContext{};
            brushContext.worldPosition = localHitPosition.Glm();
            brushContext.centerX = hit.sampleX;
            brushContext.centerZ = hit.sampleZ;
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

        if (m_terrainEditorState.activeTab == TerrainEditorState::Tab::Paint
            && (m_state.viewportHovered || m_terrainBrushStrokeState.active)
            && input.IsMouseButtonDown(Platform::MouseButton::Left)
            && TerrainPaintCanModifySplat(*terrain, m_terrainEditorState.brushStrength))
        {
            const Vec3 localHitPosition = transform->worldMatrix.Inverse().TransformPoint(hit.worldPosition);

            Scene::TerrainPaintBrushContext paintContext{};
            paintContext.worldPosition = localHitPosition.Glm();
            paintContext.centerX = hit.sampleX;
            paintContext.centerZ = hit.sampleZ;
            paintContext.radius = ComputeTerrainBrushLocalRadius(transform->worldMatrix, m_terrainEditorState.brushSize);
            paintContext.strength = std::clamp(m_terrainEditorState.brushStrength, 0.0f, 1.0f);
            paintContext.brushShape = ToSceneBrushShape(m_terrainEditorState.brushShape);
            paintContext.brushFalloff = ToSceneBrushFalloff(m_terrainEditorState.brushFalloff);
            paintContext.deltaTime = std::max(deltaTime, 0.0f);
            paintContext.layerIndex = static_cast<u32>(terrain->selectedPaintLayer);

            Scene::ApplyTerrainLayerPaintBrush(*terrain, paintContext);
            m_state.sceneDirty = true;
        }

        if (m_terrainEditorState.showChunkBoundsDebug && hit.chunk != nullptr)
        {
            const AABB chunkWorldBounds = TransformBounds(Scene::ComputeChunkBounds(*terrain, *hit.chunk), transform->worldMatrix);
            if (chunkWorldBounds.IsValid())
            {
                renderer.SubmitEditorBoundsDraw(Render::EditorBoundsDrawDesc{
                    .transform = Mat4x4::TRS(chunkWorldBounds.Center(), Quat::Identity(), chunkWorldBounds.Size()),
                    .color = Vec3(0.22f, 0.66f, 0.96f),
                });
            }
        }

        if (m_terrainEditorState.showHitPointDebug)
        {
            renderer.SubmitEditorWireDraw(Render::EditorWireDrawDesc{
                .primitive = Render::EditorWirePrimitive::Sphere,
                .transform = Mat4x4::TRS(hit.worldPosition + hit.normal * 0.04f, Quat::Identity(), Vec3(0.15f)),
                .color = Vec3(1.0f, 0.98f, 0.98f),
            });
        }

        if (m_terrainEditorState.showSurfaceNormalDebug)
        {
            const Quat normalRotation = BuildRotationFromUpToNormal(hit.normal);
            renderer.SubmitEditorWireDraw(Render::EditorWireDrawDesc{
                .primitive = Render::EditorWirePrimitive::Cylinder,
                .transform = Mat4x4::TRS(
                    hit.worldPosition + hit.normal * 1.2f,
                    normalRotation,
                    Vec3(0.08f, 1.2f, 0.08f)),
                .color = Vec3(0.95f, 0.36f, 0.22f),
            });
        }
        return;
    }

    CancelTerrainBrushStroke();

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
