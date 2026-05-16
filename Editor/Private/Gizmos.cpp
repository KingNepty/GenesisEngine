/// @file Gizmos.cpp
/// @brief Transform gizmo rendering using ImGuizmo.

#include <Genesis/Editor/Gizmos.h>
#include <Genesis/Editor/EditorPreferences.h>
#include <Genesis/Editor/SubMeshProxy.h>
#include <Genesis/Editor/UndoRedo.h>
#include <Genesis/Runtime/EngineContext.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Scene/MeshComponent.h>
#include <Genesis/Core/Math/GlmConfig.h>

#define IMGUI_DEFINE_MATH_OPERATORS
#include <imgui.h>
#include <ImGuizmo.h>

#include <glm/gtx/matrix_decompose.hpp>

namespace
{

[[nodiscard]] static Genesis::AABB GetMeshLocalBounds(Genesis::Scene::MeshGeometryType type)
{
    using Genesis::Vec3;

    switch (type)
    {
        case Genesis::Scene::MeshGeometryType::Plane:
            return Genesis::AABB(Vec3(-0.5f, -0.02f, -0.5f), Vec3(0.5f, 0.02f, 0.5f));
        case Genesis::Scene::MeshGeometryType::TerrainPatch:
            return Genesis::AABB(Vec3(0.0f, -0.02f, 0.0f), Vec3(1.0f, 0.02f, 1.0f));
        case Genesis::Scene::MeshGeometryType::Sphere:
            return Genesis::AABB(Vec3(-0.5f, -0.5f, -0.5f), Vec3(0.5f, 0.5f, 0.5f));
        case Genesis::Scene::MeshGeometryType::Cylinder:
            return Genesis::AABB(Vec3(-0.5f, -0.5f, -0.5f), Vec3(0.5f, 0.5f, 0.5f));
        case Genesis::Scene::MeshGeometryType::Cone:
            return Genesis::AABB(Vec3(-0.5f, -0.5f, -0.5f), Vec3(0.5f, 0.5f, 0.5f));
        case Genesis::Scene::MeshGeometryType::Capsule:
            return Genesis::AABB(Vec3(-0.5f, -0.5f, -0.5f), Vec3(0.5f, 0.5f, 0.5f));
        case Genesis::Scene::MeshGeometryType::Grid:
            return Genesis::AABB(Vec3(-0.5f, -0.02f, -0.5f), Vec3(0.5f, 0.02f, 0.5f));
        case Genesis::Scene::MeshGeometryType::Cube:
        default:
            return Genesis::AABB(Vec3(-0.5f, -0.5f, -0.5f), Vec3(0.5f, 0.5f, 0.5f));
    }
}

[[nodiscard]] static bool TryComputeEntityCenterWorld(const Genesis::Scene::TransformComponent& transform,
                                                      const Genesis::Scene::MeshComponent* mesh,
                                                      Genesis::Vec3& outCenterWorld)
{
    if (mesh == nullptr)
    {
        return false;
    }

    const Genesis::AABB localBounds = GetMeshLocalBounds(mesh->geometryType);
    if (!localBounds.IsValid())
    {
        return false;
    }

    const Genesis::Vec3 localCenter = (localBounds.min + localBounds.max) * 0.5f;
    outCenterWorld = transform.worldMatrix.TransformPoint(localCenter);
    return true;
}

[[nodiscard]] static bool IsGizmoPivotVisible(const glm::mat4& view,
                                              const glm::mat4& proj,
                                              Genesis::Vec3 worldPoint)
{
    const glm::mat4 viewProj = proj * view;
    const glm::vec4 clip = viewProj * glm::vec4(worldPoint.Glm(), 1.0f);
    if (clip.w <= Genesis::kEpsilon)
    {
        return false;
    }

    const glm::vec3 ndc = glm::vec3(clip) / clip.w;
    constexpr Genesis::f32 kNdcSlack = 0.25f;

    if (ndc.x < (-1.0f - kNdcSlack) || ndc.x > (1.0f + kNdcSlack)
        || ndc.y < (-1.0f - kNdcSlack) || ndc.y > (1.0f + kNdcSlack)
        || ndc.z < -kNdcSlack || ndc.z > (1.0f + kNdcSlack))
    {
        return false;
    }

    return true;
}

} // namespace

namespace Genesis::Editor
{

void Gizmos::Draw(EditorState& state,
                  ECS::Registry& registry,
                  Runtime::EngineContext& ctx,
                  [[maybe_unused]] const EditorPreferences& preferences,
                  SubMeshProxyStore& subMeshProxyStore,
                  UndoRedoSystem& undoRedo,
                  const Mat4x4& view,
                  const Mat4x4& proj,
                  f32 vpX, f32 vpY, f32 vpW, f32 vpH)
{
    if (!state.HasSelection() || state.mode != EditorMode::Edit)
    {
        m_isUsing  = false;
        m_wasUsing = false;
        return;
    }

    auto* tx = registry.TryGetComponent<Scene::TransformComponent>(state.selectedEntity);
    if (tx == nullptr)
    {
        m_isUsing  = false;
        m_wasUsing = false;
        return;
    }

    const auto* mesh = registry.TryGetComponent<Scene::MeshComponent>(state.selectedEntity);

    const bool hasSubMeshSelection = state.HasSubMeshSelection();
    Vec3 localPivot = Vec3::Zero();
    SubMeshProxyTransform subMeshProxy{};

    if (hasSubMeshSelection)
    {
        if (mesh != nullptr)
        {
            AABB localBounds{};
            if (TryResolveSubMeshLocalBounds(*mesh, ctx, state.selectedSubMeshIndex, localBounds))
            {
                localPivot = GetSubMeshLocalPivot(localBounds);
            }
        }

        subMeshProxy = subMeshProxyStore.Get(state.selectedEntity, state.selectedSubMeshIndex);
    }

    // ── ImGuizmo setup ───────────────────────────────────────────────────

    ImGuizmo::SetOrthographic(false);
    ImGuizmo::SetDrawlist(ImGui::GetWindowDrawList());
    ImGuizmo::SetRect(vpX, vpY, vpW, vpH);

    // ── Matrices ─────────────────────────────────────────────────────────

    // Our Vulkan projection has a Y-flip (proj[1][1] *= -1).
    // ImGuizmo draws into the ImDrawList (not via Vulkan), so it expects
    // a standard right-handed projection without the Vulkan Y-flip.
    // Un-flip by negating [1][1] on a local copy.
    glm::mat4 viewMat = static_cast<glm::mat4>(view);
    glm::mat4 projMat = static_cast<glm::mat4>(proj);
    projMat[1][1] *= -1.0f;   // cancel Vulkan Y-flip for ImGuizmo

    // Work on a copy of the active gizmo matrix so we can diff it.
    Mat4x4 gizmoMatrix = hasSubMeshSelection
        ? ComposeSubMeshProxyGizmoMatrix(tx->worldMatrix, localPivot, subMeshProxy)
        : tx->worldMatrix;

    if (!hasSubMeshSelection && state.gizmoPivotMode == GizmoPivotMode::Center)
    {
        Vec3 centerWorld = gizmoMatrix.GetTranslation();
        if (TryComputeEntityCenterWorld(*tx, mesh, centerWorld))
        {
            glm::mat4 centerMatrix = static_cast<glm::mat4>(gizmoMatrix);
            centerMatrix[3] = glm::vec4(centerWorld.x, centerWorld.y, centerWorld.z, 1.0f);
            gizmoMatrix = Mat4x4(centerMatrix);
        }
    }

    const bool gizmoPivotVisible = IsGizmoPivotVisible(viewMat, projMat, gizmoMatrix.GetTranslation());

    const Mat4x4 gizmoStartMatrix = gizmoMatrix;
    glm::mat4 modelMat = static_cast<glm::mat4>(gizmoMatrix);

    // ── Operation / Mode ─────────────────────────────────────────────────

    ImGuizmo::OPERATION op;
    switch (state.gizmoOp)
    {
        case GizmoOperation::Rotate:    op = ImGuizmo::ROTATE;    break;
        case GizmoOperation::Scale:     op = ImGuizmo::SCALE;     break;
        default:                        op = ImGuizmo::TRANSLATE;  break;
    }

    ImGuizmo::MODE mode = (state.gizmoSpace == GizmoSpace::Local)
        ? ImGuizmo::LOCAL
        : ImGuizmo::WORLD;

    f32 snapValues[3] = { 0.0f, 0.0f, 0.0f };
    f32* snapPtr = nullptr;
    if (state.gizmoSnapEnabled)
    {
        switch (state.gizmoOp)
        {
            case GizmoOperation::Translate:
            {
                const f32 step = (state.translateSnapIncrement > 0.001f)
                    ? state.translateSnapIncrement
                    : 0.001f;
                snapValues[0] = step;
                snapValues[1] = step;
                snapValues[2] = step;
                snapPtr = snapValues;
                break;
            }
            case GizmoOperation::Rotate:
            {
                const f32 step = (state.rotateSnapIncrementDegrees > 0.1f)
                    ? state.rotateSnapIncrementDegrees
                    : 0.1f;
                snapValues[0] = step;
                snapPtr = snapValues;
                break;
            }
            case GizmoOperation::Scale:
            {
                const f32 step = (state.scaleSnapIncrement > 0.001f)
                    ? state.scaleSnapIncrement
                    : 0.001f;
                snapValues[0] = step;
                snapValues[1] = step;
                snapValues[2] = step;
                snapPtr = snapValues;
                break;
            }
        }
    }

    // ── Record pre-drag state (first frame of new drag) ──────────────────

    bool wasUsingLastFrame = m_wasUsing;

    if (gizmoPivotVisible && !wasUsingLastFrame && ImGuizmo::IsOver())
    {
        if (hasSubMeshSelection)
        {
            m_dragStartPos = subMeshProxy.localPosition;
            m_dragStartRot = subMeshProxy.localRotation;
            m_dragStartScl = subMeshProxy.localScale;
        }
        else
        {
            m_dragStartPos = tx->localPosition;
            m_dragStartRot = tx->localRotation;
            m_dragStartScl = tx->localScale;
        }
    }

    // ── Manipulate ────────────────────────────────────────────────────────

    bool changed = false;
    if (gizmoPivotVisible)
    {
        changed = ImGuizmo::Manipulate(
            glm::value_ptr(viewMat),
            glm::value_ptr(projMat),
            op,
            mode,
            glm::value_ptr(modelMat),
            nullptr,
            snapPtr);

        m_isUsing  = ImGuizmo::IsUsing();
        m_wasUsing = m_isUsing;
    }
    else
    {
        m_isUsing  = false;
        m_wasUsing = false;
    }

    // ── Apply result ──────────────────────────────────────────────────────

    if (changed)
    {
        if (hasSubMeshSelection)
        {
            SubMeshProxyTransform newProxy{};
            if (DecomposeSubMeshProxyFromGizmo(tx->worldMatrix, localPivot, Mat4x4(modelMat), newProxy))
            {
                subMeshProxyStore.Set(state.selectedEntity, state.selectedSubMeshIndex, newProxy);
            }
        }
        else
        {
            const Mat4x4 manipulatedGizmoWorld = Mat4x4(modelMat);
            const Mat4x4 deltaWorld = Mat4x4(manipulatedGizmoWorld * gizmoStartMatrix.Inverse());
            const Mat4x4 newWorld = Mat4x4(deltaWorld * tx->worldMatrix);

            glm::vec3 scale;
            glm::quat rotation;
            glm::vec3 translation;
            glm::vec3 skew;
            glm::vec4 perspective;

            if (glm::decompose(static_cast<glm::mat4>(newWorld), scale, rotation, translation, skew, perspective))
            {
                tx->localPosition = Vec3(translation.x, translation.y, translation.z);
                tx->localRotation = Quat(rotation);
                tx->localScale    = Vec3(scale.x, scale.y, scale.z);
                tx->dirty         = true;
            }
        }
    }

    // ── Record undo command when drag finishes ────────────────────────────

    if (wasUsingLastFrame && !m_isUsing)
    {
        ECS::Entity   entity = state.selectedEntity;

        switch (state.gizmoOp)
        {
            case GizmoOperation::Translate:
            {
                EditorCommand* cmd = nullptr;
                if (hasSubMeshSelection)
                {
                    auto* subMeshCmd = new SetSubMeshProxyPositionCommand();
                    subMeshCmd->proxyStore = &subMeshProxyStore;
                    subMeshCmd->entity = entity;
                    subMeshCmd->subMeshIndex = state.selectedSubMeshIndex;
                    subMeshCmd->oldValue = m_dragStartPos;
                    subMeshCmd->newValue = subMeshProxyStore.Get(entity, state.selectedSubMeshIndex).localPosition;
                    cmd = subMeshCmd;
                }
                else
                {
                    auto* entityCmd = new SetPositionCommand();
                    entityCmd->registry = &registry;
                    entityCmd->entity   = entity;
                    entityCmd->oldValue = m_dragStartPos;
                    entityCmd->newValue = tx->localPosition;
                    cmd = entityCmd;
                }
                undoRedo.Execute(cmd);
                break;
            }
            case GizmoOperation::Rotate:
            {
                EditorCommand* cmd = nullptr;
                if (hasSubMeshSelection)
                {
                    auto* subMeshCmd = new SetSubMeshProxyRotationCommand();
                    subMeshCmd->proxyStore = &subMeshProxyStore;
                    subMeshCmd->entity = entity;
                    subMeshCmd->subMeshIndex = state.selectedSubMeshIndex;
                    subMeshCmd->oldValue = m_dragStartRot;
                    subMeshCmd->newValue = subMeshProxyStore.Get(entity, state.selectedSubMeshIndex).localRotation;
                    cmd = subMeshCmd;
                }
                else
                {
                    auto* entityCmd = new SetRotationCommand();
                    entityCmd->registry = &registry;
                    entityCmd->entity   = entity;
                    entityCmd->oldValue = m_dragStartRot;
                    entityCmd->newValue = tx->localRotation;
                    cmd = entityCmd;
                }
                undoRedo.Execute(cmd);
                break;
            }
            case GizmoOperation::Scale:
            {
                EditorCommand* cmd = nullptr;
                if (hasSubMeshSelection)
                {
                    auto* subMeshCmd = new SetSubMeshProxyScaleCommand();
                    subMeshCmd->proxyStore = &subMeshProxyStore;
                    subMeshCmd->entity = entity;
                    subMeshCmd->subMeshIndex = state.selectedSubMeshIndex;
                    subMeshCmd->oldValue = m_dragStartScl;
                    subMeshCmd->newValue = subMeshProxyStore.Get(entity, state.selectedSubMeshIndex).localScale;
                    cmd = subMeshCmd;
                }
                else
                {
                    auto* entityCmd = new SetScaleCommand();
                    entityCmd->registry = &registry;
                    entityCmd->entity   = entity;
                    entityCmd->oldValue = m_dragStartScl;
                    entityCmd->newValue = tx->localScale;
                    cmd = entityCmd;
                }
                undoRedo.Execute(cmd);
                break;
            }
        }
    }
}

} // namespace Genesis::Editor
