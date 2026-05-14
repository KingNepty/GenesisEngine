/// @file GizmoRenderer.cpp
/// @brief World-space icon overlay rendering for editor viewport gizmos.

#include <Genesis/Editor/GizmoRenderer.h>

#include <Genesis/Editor/EditorState.h>
#include <Genesis/Renderer/Renderer.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/Scene/ActiveComponent.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Scene/CameraComponent.h>
#include <Genesis/Scene/LightComponent.h>
#include <Genesis/Scene/ParticleSystemComponent.h>
#include <Genesis/Scene/NameComponent.h>
#include <Genesis/Core/Math/GlmConfig.h>
#include <Genesis/Core/Log/Log.h>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cctype>
#include <limits>
#include <string>
#include <unordered_set>
#include <vector>

#include <stb_image.h>

namespace Genesis::Editor
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Editor;
static constexpr f32 kIconHalfSizePixels = 12.0f;
static constexpr f32 kIconHoverHalfSizePixels = 14.0f;
static constexpr f32 kIconHitHalfSizePixels = 14.0f;

struct IconDescriptors
{
    void* cameraTextureId = nullptr;
    bool cameraValid = false;
    void* lightTextureId = nullptr;
    bool lightValid = false;
    void* particleTextureId = nullptr;
    bool particleValid = false;
    void* spawnPointTextureId = nullptr;
    bool spawnPointValid = false;
    void* audioTextureId = nullptr;
    bool audioValid = false;
};

[[nodiscard]] constexpr u64 MakeEntityKey(ECS::Entity entity)
{
    return (static_cast<u64>(entity.generation) << 32ull) | static_cast<u64>(entity.index);
}

[[nodiscard]] bool ProjectWorldPoint(const Mat4x4& viewProj,
                                     Vec3 worldPoint,
                                     const EditorState& state,
                                     ImVec2& outPoint)
{
    const glm::vec4 clip = static_cast<glm::mat4>(viewProj) * glm::vec4(worldPoint.Glm(), 1.0f);
    if (clip.w <= kEpsilon)
    {
        return false;
    }

    const glm::vec3 ndc = glm::vec3(clip) / clip.w;
    if (ndc.z < -0.25f || ndc.z > 1.25f)
    {
        return false;
    }

    // Camera projection is Vulkan Y-flipped for renderer submission.
    // ImGui overlay mapping expects non-flipped NDC Y, same as ImGuizmo overlays.
    const f32 overlayNdcY = -ndc.y;

    const f32 uvSpanX = state.viewportUvMaxX - state.viewportUvMinX;
    const f32 uvSpanY = state.viewportUvMaxY - state.viewportUvMinY;
    if (uvSpanX <= 0.0f || uvSpanY <= 0.0f)
    {
        return false;
    }

    const f32 normalizedX = ((ndc.x * 0.5f) + 0.5f - state.viewportUvMinX) / uvSpanX;
    const f32 normalizedY = ((1.0f - ((overlayNdcY * 0.5f) + 0.5f)) - state.viewportUvMinY) / uvSpanY;

    outPoint.x = state.viewportScreenX + normalizedX * state.viewportWidth;
    outPoint.y = state.viewportScreenY + normalizedY * state.viewportHeight;
    return true;
}

[[nodiscard]] bool NameContainsToken(const Scene::NameComponent* name, const char* token)
{
    if (name == nullptr || token == nullptr || token[0] == '\0')
    {
        return false;
    }

    std::string lowered = name->name;
    std::transform(
        lowered.begin(),
        lowered.end(),
        lowered.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    return lowered.find(token) != std::string::npos;
}

template <typename Visitor>
void ForEachProjectedIcon(ECS::Registry& registry,
                          const Mat4x4& viewProjection,
                          const EditorState& state,
                          const IconDescriptors& icons,
                          Visitor&& visitor)
{
    std::unordered_set<u64> drawnEntities{};
    drawnEntities.reserve(1024);

    auto submitEntity = [&](ECS::Entity entity, void* textureId, bool iconValid)
    {
        if (!iconValid || textureId == nullptr)
        {
            return;
        }

        if (!entity.IsValid() || !Scene::IsEntityActiveInHierarchy(entity, registry))
        {
            return;
        }

        const Scene::TransformComponent* transform = registry.TryGetComponent<Scene::TransformComponent>(entity);
        if (transform == nullptr)
        {
            return;
        }

        const u64 entityKey = MakeEntityKey(entity);
        if (!drawnEntities.insert(entityKey).second)
        {
            return;
        }

        ImVec2 point{};
        if (!ProjectWorldPoint(viewProjection, transform->worldMatrix.GetTranslation(), state, point))
        {
            return;
        }

        visitor(entity, textureId, point);
    };

    ECS::Query<ECS::Read<Scene::TransformComponent>, ECS::Read<Scene::CameraComponent>> cameraQuery(registry);
    cameraQuery.ForEachWithEntity(
        [&](ECS::Entity entity, const Scene::TransformComponent&, const Scene::CameraComponent&)
        {
            submitEntity(entity, icons.cameraTextureId, icons.cameraValid);
        });

    ECS::Query<ECS::Read<Scene::TransformComponent>, ECS::Read<Scene::DirectionalLightComponent>> directionalLightQuery(registry);
    directionalLightQuery.ForEachWithEntity(
        [&](ECS::Entity entity, const Scene::TransformComponent&, const Scene::DirectionalLightComponent&)
        {
            submitEntity(entity, icons.lightTextureId, icons.lightValid);
        });

    ECS::Query<ECS::Read<Scene::TransformComponent>, ECS::Read<Scene::PointLightComponent>> pointLightQuery(registry);
    pointLightQuery.ForEachWithEntity(
        [&](ECS::Entity entity, const Scene::TransformComponent&, const Scene::PointLightComponent&)
        {
            submitEntity(entity, icons.lightTextureId, icons.lightValid);
        });

    ECS::Query<ECS::Read<Scene::TransformComponent>, ECS::Read<Scene::SpotLightComponent>> spotLightQuery(registry);
    spotLightQuery.ForEachWithEntity(
        [&](ECS::Entity entity, const Scene::TransformComponent&, const Scene::SpotLightComponent&)
        {
            submitEntity(entity, icons.lightTextureId, icons.lightValid);
        });

    ECS::Query<ECS::Read<Scene::TransformComponent>, ECS::Read<Scene::SkylightComponent>> skylightQuery(registry);
    skylightQuery.ForEachWithEntity(
        [&](ECS::Entity entity, const Scene::TransformComponent&, const Scene::SkylightComponent&)
        {
            submitEntity(entity, icons.lightTextureId, icons.lightValid);
        });

    ECS::Query<ECS::Read<Scene::TransformComponent>, ECS::Read<Scene::ParticleSystemComponent>> particleQuery(registry);
    particleQuery.ForEachWithEntity(
        [&](ECS::Entity entity, const Scene::TransformComponent&, const Scene::ParticleSystemComponent&)
        {
            submitEntity(entity, icons.particleTextureId, icons.particleValid);
        });

    ECS::Query<ECS::Read<Scene::TransformComponent>, ECS::Read<Scene::NameComponent>> namedQuery(registry);
    namedQuery.ForEachWithEntity(
        [&](ECS::Entity entity, const Scene::TransformComponent&, const Scene::NameComponent& name)
        {
            if (NameContainsToken(&name, "spawn"))
            {
                submitEntity(entity, icons.spawnPointTextureId, icons.spawnPointValid);
            }
            else if (NameContainsToken(&name, "audio") || NameContainsToken(&name, "sound"))
            {
                submitEntity(entity, icons.audioTextureId, icons.audioValid);
            }
        });
}

[[nodiscard]] ECS::Entity FindHoveredIconEntity(ECS::Registry& registry,
                                                const Mat4x4& viewProjection,
                                                const EditorState& state,
                                                const IconDescriptors& icons,
                                                const ImVec2& mousePos)
{
    ECS::Entity hoveredEntity = ECS::Entity::Invalid();
    f32 bestDistanceSq = std::numeric_limits<f32>::max();

    ForEachProjectedIcon(
        registry,
        viewProjection,
        state,
        icons,
        [&](ECS::Entity entity, void*, const ImVec2& point)
        {
            const f32 dx = mousePos.x - point.x;
            const f32 dy = mousePos.y - point.y;
            if (std::abs(dx) > kIconHitHalfSizePixels || std::abs(dy) > kIconHitHalfSizePixels)
            {
                return;
            }

            const f32 distanceSq = dx * dx + dy * dy;
            if (distanceSq >= bestDistanceSq)
            {
                return;
            }

            bestDistanceSq = distanceSq;
            hoveredEntity = entity;
        });

    return hoveredEntity;
}

[[nodiscard]] ImU32 GetIconTintColor(bool hovered, bool selected)
{
    if (hovered)
    {
        return IM_COL32(255, 244, 170, 255);
    }

    if (selected)
    {
        return IM_COL32(180, 225, 255, 255);
    }

    return IM_COL32(255, 255, 255, 255);
}

[[nodiscard]] f32 GetIconHalfSizePixels(bool hovered)
{
    return hovered ? kIconHoverHalfSizePixels : kIconHalfSizePixels;
}

} // namespace

bool GizmoRenderer::Initialize(Render::Renderer& renderer, const std::filesystem::path& projectRoot)
{
    if (m_initialized)
    {
        return true;
    }

    const std::filesystem::path iconRoot = projectRoot / "assets" / "icons";

    bool allLoaded = true;
    allLoaded = LoadIcon(renderer, iconRoot / "camera.png", m_cameraIcon) && allLoaded;
    allLoaded = LoadIcon(renderer, iconRoot / "light.png", m_lightIcon) && allLoaded;
    allLoaded = LoadIcon(renderer, iconRoot / "particle.png", m_particleIcon) && allLoaded;
    allLoaded = LoadIcon(renderer, iconRoot / "spawnPoint.png", m_spawnPointIcon) && allLoaded;
    allLoaded = LoadIcon(renderer, iconRoot / "audio.png", m_audioIcon) && allLoaded;

    m_initialized = true;

    if (!allLoaded)
    {
        GEN_LOG_WARN(kLogCategory, "[GizmoRenderer] One or more viewport icon textures failed to load");
    }

    return true;
}

void GizmoRenderer::Shutdown()
{
    m_cameraIcon = {};
    m_lightIcon = {};
    m_particleIcon = {};
    m_spawnPointIcon = {};
    m_audioIcon = {};
    m_initialized = false;
}

bool GizmoRenderer::HandleViewportInput(ECS::Registry& registry,
                                        const Mat4x4& viewProjection,
                                        EditorState& state,
                                        bool allowLeftClickSelection)
{
    m_hoveredEntity = ECS::Entity::Invalid();

    if (!IsInitialized()
        || state.viewportWidth <= 0.0f
        || state.viewportHeight <= 0.0f)
    {
        return false;
    }

    const ImVec2 mousePos = ImGui::GetMousePos();
    const ImVec2 viewportMin(state.viewportScreenX, state.viewportScreenY);
    const ImVec2 viewportMax(state.viewportScreenX + state.viewportWidth, state.viewportScreenY + state.viewportHeight);
    const bool mouseInsideViewport =
        mousePos.x >= viewportMin.x && mousePos.x <= viewportMax.x
        && mousePos.y >= viewportMin.y && mousePos.y <= viewportMax.y;

    if (!mouseInsideViewport)
    {
        return false;
    }

    IconDescriptors icons{};
    icons.cameraTextureId = m_cameraIcon.textureId;
    icons.cameraValid = m_cameraIcon.valid;
    icons.lightTextureId = m_lightIcon.textureId;
    icons.lightValid = m_lightIcon.valid;
    icons.particleTextureId = m_particleIcon.textureId;
    icons.particleValid = m_particleIcon.valid;
    icons.spawnPointTextureId = m_spawnPointIcon.textureId;
    icons.spawnPointValid = m_spawnPointIcon.valid;
    icons.audioTextureId = m_audioIcon.textureId;
    icons.audioValid = m_audioIcon.valid;

    m_hoveredEntity = FindHoveredIconEntity(registry, viewProjection, state, icons, mousePos);

    // Avoid consuming clicks for the selected entity icon while the transform
    // gizmo is active in edit mode. The transform gizmo is the authoritative
    // interaction target for the selected entity.
    if (state.mode == EditorMode::Edit
        && state.selectedEntity.IsValid()
        && m_hoveredEntity == state.selectedEntity)
    {
        m_hoveredEntity = ECS::Entity::Invalid();
    }

    if (!allowLeftClickSelection
        || !m_hoveredEntity.IsValid()
        || !ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    {
        return false;
    }

    state.selectedEntity = m_hoveredEntity;
    state.selectedSubMeshIndex = EditorState::kInvalidSubMeshIndex;
    return true;
}

void GizmoRenderer::Draw(ECS::Registry& registry,
                         const Mat4x4& viewProjection,
                         const EditorState& state) const
{
    if (!IsInitialized()
        || state.viewportWidth <= 0.0f
        || state.viewportHeight <= 0.0f)
    {
        return;
    }

    ImDrawList* drawList = ImGui::GetForegroundDrawList();
    if (drawList == nullptr)
    {
        return;
    }

    const ImVec2 clipMin(state.viewportScreenX, state.viewportScreenY);
    const ImVec2 clipMax(state.viewportScreenX + state.viewportWidth, state.viewportScreenY + state.viewportHeight);

    drawList->PushClipRect(clipMin, clipMax, true);

    IconDescriptors icons{};
    icons.cameraTextureId = m_cameraIcon.textureId;
    icons.cameraValid = m_cameraIcon.valid;
    icons.lightTextureId = m_lightIcon.textureId;
    icons.lightValid = m_lightIcon.valid;
    icons.particleTextureId = m_particleIcon.textureId;
    icons.particleValid = m_particleIcon.valid;
    icons.spawnPointTextureId = m_spawnPointIcon.textureId;
    icons.spawnPointValid = m_spawnPointIcon.valid;
    icons.audioTextureId = m_audioIcon.textureId;
    icons.audioValid = m_audioIcon.valid;

    const ECS::Entity hoveredEntity = m_hoveredEntity;

    ForEachProjectedIcon(
        registry,
        viewProjection,
        state,
        icons,
        [&](ECS::Entity entity, void* textureId, const ImVec2& point)
        {
            if (state.mode == EditorMode::Edit
                && state.selectedEntity.IsValid()
                && entity == state.selectedEntity)
            {
                return;
            }

            const bool isHovered = hoveredEntity.IsValid() && hoveredEntity == entity;
            const bool isSelected = state.selectedEntity.IsValid() && state.selectedEntity == entity;
            const f32 halfSize = GetIconHalfSizePixels(isHovered);
            const ImVec2 iconMin(point.x - halfSize, point.y - halfSize);
            const ImVec2 iconMax(point.x + halfSize, point.y + halfSize);

            drawList->AddImage(
                reinterpret_cast<ImTextureID>(textureId),
                iconMin,
                iconMax,
                ImVec2(0.0f, 0.0f),
                ImVec2(1.0f, 1.0f),
                GetIconTintColor(isHovered, isSelected));

            if (isHovered)
            {
                drawList->AddRect(iconMin, iconMax, IM_COL32(255, 220, 120, 255), 3.0f, ImDrawFlags_None, 1.5f);
            }
        });

    drawList->PopClipRect();
}

bool GizmoRenderer::LoadIcon(Render::Renderer& renderer,
                             const std::filesystem::path& iconPath,
                             IconHandle& outIcon)
{
    outIcon = {};

    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc* pixels = stbi_load(iconPath.string().c_str(), &width, &height, &channels, 4);
    if (pixels == nullptr || width <= 0 || height <= 0)
    {
        if (pixels != nullptr)
        {
            stbi_image_free(pixels);
        }
        GEN_LOG_WARN(kLogCategory, "[GizmoRenderer] Failed to load icon: %s", iconPath.string().c_str());
        return false;
    }

    const usize pixelBytes = static_cast<usize>(width) * static_cast<usize>(height) * 4u;

    u32 textureIndex = 0;
    void* imguiTextureId = nullptr;
    const bool uploaded = renderer.RegisterRuntimeTextureRgba8ImGui(
        Span<const u8>(reinterpret_cast<const u8*>(pixels), pixelBytes),
        static_cast<u32>(width),
        static_cast<u32>(height),
        textureIndex,
        imguiTextureId,
        false);

    stbi_image_free(pixels);

    if (!uploaded || imguiTextureId == nullptr)
    {
        GEN_LOG_WARN(kLogCategory, "[GizmoRenderer] Failed to upload icon texture: %s", iconPath.string().c_str());
        return false;
    }

    outIcon.textureId = imguiTextureId;
    outIcon.valid = true;
    return true;
}

} // namespace Genesis::Editor
