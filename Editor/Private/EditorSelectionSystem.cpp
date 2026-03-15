/// @file EditorSelectionSystem.cpp
/// @brief Editor-only selection orchestration for viewport picking and box selection.

#include <Genesis/Editor/EditorSelectionSystem.h>

#include <Genesis/Editor/EditorPreferences.h>
#include <Genesis/Editor/EditorState.h>
#include <Genesis/Renderer/Renderer.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/Scene/Camera.h>
#include <Genesis/Core/Math/GlmConfig.h>

#include <imgui.h>

#include <algorithm>
#include <cmath>

namespace Genesis::Editor
{

namespace
{
static constexpr f32 kClickDragThresholdPixels = 4.0f;

[[nodiscard]] constexpr u64 MakeEntityKey(ECS::Entity entity)
{
    return (static_cast<u64>(entity.generation) << 32ull) | static_cast<u64>(entity.index);
}

struct ScreenRect
{
    f32 minX = 0.0f;
    f32 minY = 0.0f;
    f32 maxX = 0.0f;
    f32 maxY = 0.0f;
};

[[nodiscard]] bool ProjectWorldPoint(const Mat4x4& viewProj,
                                     Vec3 worldPoint,
                                     f32 viewportScreenX,
                                     f32 viewportScreenY,
                                     f32 viewportWidth,
                                     f32 viewportHeight,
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

    outPoint.x = viewportScreenX + ((ndc.x * 0.5f) + 0.5f) * viewportWidth;
    outPoint.y = viewportScreenY + (1.0f - ((ndc.y * 0.5f) + 0.5f)) * viewportHeight;
    return true;
}

[[nodiscard]] bool ProjectWorldBoundsToScreenRect(const Scene::Camera& camera,
                                                  const AABB& worldBounds,
                                                  f32 viewportScreenX,
                                                  f32 viewportScreenY,
                                                  f32 viewportWidth,
                                                  f32 viewportHeight,
                                                  ScreenRect& outRect)
{
    if (!worldBounds.IsValid())
    {
        return false;
    }

    const Vec3 corners[8] = {
        Vec3(worldBounds.min.x, worldBounds.min.y, worldBounds.min.z),
        Vec3(worldBounds.max.x, worldBounds.min.y, worldBounds.min.z),
        Vec3(worldBounds.min.x, worldBounds.max.y, worldBounds.min.z),
        Vec3(worldBounds.max.x, worldBounds.max.y, worldBounds.min.z),
        Vec3(worldBounds.min.x, worldBounds.min.y, worldBounds.max.z),
        Vec3(worldBounds.max.x, worldBounds.min.y, worldBounds.max.z),
        Vec3(worldBounds.min.x, worldBounds.max.y, worldBounds.max.z),
        Vec3(worldBounds.max.x, worldBounds.max.y, worldBounds.max.z),
    };

    glm::mat4 viewMat = static_cast<glm::mat4>(camera.GetViewMatrix());
    glm::mat4 projMat = static_cast<glm::mat4>(camera.GetProjectionMatrix());
    projMat[1][1] *= -1.0f;
    const Mat4x4 viewProj = Mat4x4(projMat * viewMat);

    ImVec2 point{};
    bool anyProjected = false;
    outRect.minX = kF32Max;
    outRect.minY = kF32Max;
    outRect.maxX = kF32Lowest;
    outRect.maxY = kF32Lowest;

    for (u32 i = 0; i < 8; ++i)
    {
        if (!ProjectWorldPoint(viewProj,
                               corners[i],
                               viewportScreenX,
                               viewportScreenY,
                               viewportWidth,
                               viewportHeight,
                               point))
        {
            continue;
        }

        anyProjected = true;
        outRect.minX = (point.x < outRect.minX) ? point.x : outRect.minX;
        outRect.minY = (point.y < outRect.minY) ? point.y : outRect.minY;
        outRect.maxX = (point.x > outRect.maxX) ? point.x : outRect.maxX;
        outRect.maxY = (point.y > outRect.maxY) ? point.y : outRect.maxY;
    }

    return anyProjected;
}

[[nodiscard]] ScreenRect BuildNormalizedRect(f32 x0, f32 y0, f32 x1, f32 y1)
{
    ScreenRect rect{};
    rect.minX = (x0 < x1) ? x0 : x1;
    rect.minY = (y0 < y1) ? y0 : y1;
    rect.maxX = (x0 > x1) ? x0 : x1;
    rect.maxY = (y0 > y1) ? y0 : y1;
    return rect;
}

[[nodiscard]] bool Intersects(const ScreenRect& a, const ScreenRect& b)
{
    return !(a.maxX < b.minX || a.minX > b.maxX || a.maxY < b.minY || a.minY > b.maxY);
}

} // anonymous namespace

void EditorSelectionSystem::SyncFromEditorState(const EditorState& state)
{
    if (!IsExternalSelectionChange(state))
    {
        return;
    }

    if (!state.selectedEntity.IsValid())
    {
        Clear();
        return;
    }

    SetSingle(state.selectedEntity, state.selectedSubMeshIndex);
}

void EditorSelectionSystem::ApplyToEditorState(EditorState& state)
{
    if (m_state.selected.empty())
    {
        state.ClearSelection();
        m_lastAppliedPrimary = ECS::Entity::Invalid();
        m_lastAppliedSubMeshIndex = kInvalidSubMeshIndex;
        return;
    }

    state.selectedEntity = m_state.selected.front();
    state.selectedSubMeshIndex = m_primarySubMeshIndex;
    m_lastAppliedPrimary = state.selectedEntity;
    m_lastAppliedSubMeshIndex = state.selectedSubMeshIndex;
}

void EditorSelectionSystem::Validate(const ECS::Registry& registry)
{
    if (m_state.hovered.IsValid() && !registry.IsAlive(m_state.hovered))
    {
        m_state.hovered = ECS::Entity::Invalid();
    }

    m_state.selected.erase(
        std::remove_if(
            m_state.selected.begin(),
            m_state.selected.end(),
            [&registry](ECS::Entity entity)
            {
                return !entity.IsValid() || !registry.IsAlive(entity);
            }),
        m_state.selected.end());

    if (m_state.selected.empty())
    {
        m_primarySubMeshIndex = kInvalidSubMeshIndex;
    }
    else if (m_state.selected.size() > 1)
    {
        m_primarySubMeshIndex = kInvalidSubMeshIndex;
    }
}

void EditorSelectionSystem::BeginRenderableRegistration()
{
    m_visibleRenderables.clear();
    m_visibleEntities.clear();
    m_visibleIndexByObjectId.clear();
    m_visibleEntityIndexByKey.clear();
    m_visibleRenderables.reserve(2048);
    m_visibleEntities.reserve(1024);
}

u32 EditorSelectionSystem::RegisterRenderable(ECS::Entity entity,
                                              u32 subMeshIndex,
                                              const AABB& worldBounds)
{
    if (!entity.IsValid() || !worldBounds.IsValid())
    {
        return 0;
    }

    const StableRenderableKey key{ entity.index, entity.generation, subMeshIndex };
    auto it = m_stableObjectIds.find(key);
    if (it == m_stableObjectIds.end())
    {
        const u32 objectId = m_nextStableObjectId++;
        it = m_stableObjectIds.emplace(key, objectId).first;
    }

    const usize visibleIndex = m_visibleRenderables.size();
    m_visibleRenderables.push_back(VisibleRenderable{ it->second, entity, subMeshIndex, worldBounds });
    m_visibleIndexByObjectId[it->second] = visibleIndex;

    const u64 entityKey = MakeEntityKey(entity);
    const auto entityIt = m_visibleEntityIndexByKey.find(entityKey);
    if (entityIt == m_visibleEntityIndexByKey.end())
    {
        m_visibleEntityIndexByKey.emplace(entityKey, m_visibleEntities.size());
        m_visibleEntities.push_back(VisibleEntityBounds{ entity, worldBounds });
    }
    else
    {
        AABB& entityBounds = m_visibleEntities[entityIt->second].worldBounds;
        entityBounds.Expand(worldBounds);
    }

    return it->second;
}

bool EditorSelectionSystem::HasSelection() const
{
    return !m_state.selected.empty();
}

ECS::Entity EditorSelectionSystem::PrimarySelection() const
{
    return m_state.selected.empty() ? ECS::Entity::Invalid() : m_state.selected.front();
}

u32 EditorSelectionSystem::PrimarySubMeshIndex() const
{
    return m_primarySubMeshIndex;
}

Render::EditorSelectionDebugView EditorSelectionSystem::DebugView() const
{
    if (m_showIdBufferDebug)
    {
        return Render::EditorSelectionDebugView::IdBuffer;
    }
    if (m_showMaskDebug)
    {
        return Render::EditorSelectionDebugView::Mask;
    }
    return Render::EditorSelectionDebugView::None;
}

void EditorSelectionSystem::SetSingle(ECS::Entity entity, u32 subMeshIndex)
{
    m_state.selected.clear();
    if (entity.IsValid())
    {
        m_state.selected.push_back(entity);
    }
    m_primarySubMeshIndex = entity.IsValid() ? subMeshIndex : kInvalidSubMeshIndex;
}

void EditorSelectionSystem::Clear()
{
    m_state.hovered = ECS::Entity::Invalid();
    m_state.selected.clear();
    m_primarySubMeshIndex = kInvalidSubMeshIndex;
}

bool EditorSelectionSystem::IsEntitySelected(ECS::Entity entity) const
{
    return ContainsEntity(entity);
}

bool EditorSelectionSystem::IsRenderableSelected(ECS::Entity entity, u32 subMeshIndex) const
{
    if (!ContainsEntity(entity))
    {
        return false;
    }

    if (m_state.selected.size() == 1
        && m_state.selected.front() == entity
        && m_primarySubMeshIndex != kInvalidSubMeshIndex)
    {
        return subMeshIndex == m_primarySubMeshIndex;
    }

    return true;
}

bool EditorSelectionSystem::ResolveObjectId(u32 objectId,
                                            ECS::Entity& outEntity,
                                            u32& outSubMeshIndex) const
{
    outEntity = ECS::Entity::Invalid();
    outSubMeshIndex = kInvalidSubMeshIndex;

    const auto it = m_visibleIndexByObjectId.find(objectId);
    if (it == m_visibleIndexByObjectId.end() || it->second >= m_visibleRenderables.size())
    {
        return false;
    }

    const VisibleRenderable& renderable = m_visibleRenderables[it->second];
    outEntity = renderable.entity;
    outSubMeshIndex = renderable.subMeshIndex;
    return outEntity.IsValid();
}

void EditorSelectionSystem::RequestPick(u32 viewportPixelX, u32 viewportPixelY)
{
    m_pickRequested = true;
    m_pickPixelX = viewportPixelX;
    m_pickPixelY = viewportPixelY;
}

void EditorSelectionSystem::ConsumeRendererPick(Render::Renderer& renderer,
                                                ECS::Registry& registry,
                                                EditorState& state)
{
    u32 objectId = 0;
    if (!renderer.ConsumeViewportSelectionPickResult(objectId))
    {
        if (m_pickRequested)
        {
            renderer.RequestViewportSelectionPick(m_pickPixelX, m_pickPixelY);
            m_pickRequested = false;
        }
        return;
    }

    ECS::Entity picked = ECS::Entity::Invalid();
    u32 pickedSubMeshIndex = kInvalidSubMeshIndex;
    if (objectId != 0 && ResolveObjectId(objectId, picked, pickedSubMeshIndex) && registry.IsAlive(picked))
    {
        m_state.hovered = picked;
        SetSingle(picked, pickedSubMeshIndex);
    }
    else
    {
        m_state.hovered = ECS::Entity::Invalid();
        Clear();
    }

    ApplyToEditorState(state);
}

void EditorSelectionSystem::BeginPointerDrag(f32 localMouseX, f32 localMouseY)
{
    m_dragActive = true;
    m_dragStartX = localMouseX;
    m_dragStartY = localMouseY;
    m_dragCurrentX = localMouseX;
    m_dragCurrentY = localMouseY;
}

void EditorSelectionSystem::UpdatePointerDrag(f32 localMouseX, f32 localMouseY)
{
    if (!m_dragActive)
    {
        return;
    }

    m_dragCurrentX = localMouseX;
    m_dragCurrentY = localMouseY;
}

bool EditorSelectionSystem::IsBoxSelecting() const
{
    if (!m_dragActive)
    {
        return false;
    }

    const f32 dx = m_dragCurrentX - m_dragStartX;
    const f32 dy = m_dragCurrentY - m_dragStartY;
    return (std::fabs(dx) >= kClickDragThresholdPixels) || (std::fabs(dy) >= kClickDragThresholdPixels);
}

bool EditorSelectionSystem::FinishPointerDrag(const Scene::Camera& camera,
                                              EditorState& state,
                                              f32 viewportWidth,
                                              f32 viewportHeight)
{
    if (!m_dragActive)
    {
        return false;
    }

    const bool performBoxSelection = IsBoxSelecting();
    const ScreenRect dragRect = BuildNormalizedRect(
        m_dragStartX,
        m_dragStartY,
        m_dragCurrentX,
        m_dragCurrentY);

    m_dragActive = false;

    if (!performBoxSelection)
    {
        return false;
    }

    m_boxSelectionScratch.clear();
    m_boxSelectionScratch.reserve(m_visibleEntities.size());

    for (const VisibleEntityBounds& visibleEntity : m_visibleEntities)
    {
        ScreenRect projectedRect{};
        if (!ProjectWorldBoundsToScreenRect(camera,
                                            visibleEntity.worldBounds,
                                            0.0f,
                                            0.0f,
                                            viewportWidth,
                                            viewportHeight,
                                            projectedRect))
        {
            continue;
        }

        if (!Intersects(projectedRect, dragRect))
        {
            continue;
        }

        m_boxSelectionScratch.push_back(visibleEntity.entity);
    }

    m_state.selected = m_boxSelectionScratch;
    m_primarySubMeshIndex = kInvalidSubMeshIndex;
    ApplyToEditorState(state);
    return true;
}

bool EditorSelectionSystem::ComputeSelectedScreenBounds(const Scene::Camera& camera,
                                                        f32 viewportWidth,
                                                        f32 viewportHeight,
                                                        f32 paddingPixels,
                                                        u32& outX,
                                                        u32& outY,
                                                        u32& outWidth,
                                                        u32& outHeight) const
{
    outX = 0;
    outY = 0;
    outWidth = 0;
    outHeight = 0;

    if (viewportWidth <= 0.0f || viewportHeight <= 0.0f)
    {
        return false;
    }

    ScreenRect aggregateRect{};
    aggregateRect.minX = kF32Max;
    aggregateRect.minY = kF32Max;
    aggregateRect.maxX = kF32Lowest;
    aggregateRect.maxY = kF32Lowest;
    bool anyProjected = false;

    for (const VisibleEntityBounds& visibleEntity : m_visibleEntities)
    {
        if (!ContainsEntity(visibleEntity.entity))
        {
            continue;
        }

        ScreenRect projectedRect{};
        if (!ProjectWorldBoundsToScreenRect(camera,
                                            visibleEntity.worldBounds,
                                            0.0f,
                                            0.0f,
                                            viewportWidth,
                                            viewportHeight,
                                            projectedRect))
        {
            continue;
        }

        anyProjected = true;
        aggregateRect.minX = (projectedRect.minX < aggregateRect.minX) ? projectedRect.minX : aggregateRect.minX;
        aggregateRect.minY = (projectedRect.minY < aggregateRect.minY) ? projectedRect.minY : aggregateRect.minY;
        aggregateRect.maxX = (projectedRect.maxX > aggregateRect.maxX) ? projectedRect.maxX : aggregateRect.maxX;
        aggregateRect.maxY = (projectedRect.maxY > aggregateRect.maxY) ? projectedRect.maxY : aggregateRect.maxY;
    }

    if (!anyProjected)
    {
        return false;
    }

    const f32 padding = (paddingPixels > 0.0f) ? paddingPixels : 0.0f;
    const f32 minX = std::clamp(std::floor(aggregateRect.minX - padding), 0.0f, viewportWidth);
    const f32 minY = std::clamp(std::floor(aggregateRect.minY - padding), 0.0f, viewportHeight);
    const f32 maxX = std::clamp(std::ceil(aggregateRect.maxX + padding), 0.0f, viewportWidth);
    const f32 maxY = std::clamp(std::ceil(aggregateRect.maxY + padding), 0.0f, viewportHeight);

    if (maxX <= minX || maxY <= minY)
    {
        return false;
    }

    outX = static_cast<u32>(minX);
    outY = static_cast<u32>(minY);
    outWidth = static_cast<u32>(maxX - minX);
    outHeight = static_cast<u32>(maxY - minY);
    return (outWidth > 0u) && (outHeight > 0u);
}

void EditorSelectionSystem::DrawViewportOverlay(const Scene::Camera& camera,
                                                const EditorPreferences& preferences,
                                                f32 viewportScreenX,
                                                f32 viewportScreenY,
                                                f32 viewportWidth,
                                                f32 viewportHeight) const
{
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    const ImU32 accentColor = ImGui::ColorConvertFloat4ToU32(
        ImVec4(preferences.selectionColor.x,
               preferences.selectionColor.y,
               preferences.selectionColor.z,
               1.0f));

    if (m_dragActive)
    {
        const ScreenRect dragRect = BuildNormalizedRect(
            m_dragStartX + viewportScreenX,
            m_dragStartY + viewportScreenY,
            m_dragCurrentX + viewportScreenX,
            m_dragCurrentY + viewportScreenY);
        drawList->AddRect(
            ImVec2(dragRect.minX, dragRect.minY),
            ImVec2(dragRect.maxX, dragRect.maxY),
            accentColor,
            0.0f,
            0,
            1.5f);
        drawList->AddRectFilled(
            ImVec2(dragRect.minX, dragRect.minY),
            ImVec2(dragRect.maxX, dragRect.maxY),
            IM_COL32(255, 196, 64, 32));
    }

    if (!m_showProjectedAabbs)
    {
        return;
    }

    for (const VisibleEntityBounds& visibleEntity : m_visibleEntities)
    {
        ScreenRect projectedRect{};
        if (!ProjectWorldBoundsToScreenRect(camera,
                                            visibleEntity.worldBounds,
                                            viewportScreenX,
                                            viewportScreenY,
                                            viewportWidth,
                                            viewportHeight,
                                            projectedRect))
        {
            continue;
        }

        const bool selected = ContainsEntity(visibleEntity.entity);
        const ImU32 rectColor = selected ? accentColor : IM_COL32(128, 196, 255, 120);
        drawList->AddRect(
            ImVec2(projectedRect.minX, projectedRect.minY),
            ImVec2(projectedRect.maxX, projectedRect.maxY),
            rectColor,
            0.0f,
            0,
            selected ? 2.0f : 1.0f);
    }
}

void EditorSelectionSystem::ToggleIdBufferDebug()
{
    m_showIdBufferDebug = !m_showIdBufferDebug;
    if (m_showIdBufferDebug)
    {
        m_showMaskDebug = false;
    }
}

void EditorSelectionSystem::ToggleMaskDebug()
{
    m_showMaskDebug = !m_showMaskDebug;
    if (m_showMaskDebug)
    {
        m_showIdBufferDebug = false;
    }
}

void EditorSelectionSystem::ToggleProjectedAabbs()
{
    m_showProjectedAabbs = !m_showProjectedAabbs;
}

bool EditorSelectionSystem::ContainsEntity(ECS::Entity entity) const
{
    for (const ECS::Entity selected : m_state.selected)
    {
        if (selected == entity)
        {
            return true;
        }
    }
    return false;
}

bool EditorSelectionSystem::IsExternalSelectionChange(const EditorState& state) const
{
    return state.selectedEntity != m_lastAppliedPrimary
        || state.selectedSubMeshIndex != m_lastAppliedSubMeshIndex;
}

} // namespace Genesis::Editor
