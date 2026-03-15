/// @file Gizmos.cpp
/// @brief Transform gizmo rendering using ImGuizmo.

#include <Genesis/Editor/Gizmos.h>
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

namespace Genesis::Editor
{

void Gizmos::Draw(EditorState& state,
                  ECS::Registry& registry,
                  Runtime::EngineContext& ctx,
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

    const bool hasSubMeshSelection = state.HasSubMeshSelection();
    Vec3 localPivot = Vec3::Zero();
    SubMeshProxyTransform subMeshProxy{};

    if (hasSubMeshSelection)
    {
        if (const auto* mesh = registry.TryGetComponent<Scene::MeshComponent>(state.selectedEntity))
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
    const Mat4x4 gizmoMatrix = hasSubMeshSelection
        ? ComposeSubMeshProxyGizmoMatrix(tx->worldMatrix, localPivot, subMeshProxy)
        : tx->worldMatrix;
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

    // ── Record pre-drag state (first frame of new drag) ──────────────────

    bool wasUsingLastFrame = m_wasUsing;

    if (!wasUsingLastFrame && ImGuizmo::IsOver())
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

    bool changed = ImGuizmo::Manipulate(
        glm::value_ptr(viewMat),
        glm::value_ptr(projMat),
        op,
        mode,
        glm::value_ptr(modelMat));

    m_isUsing  = ImGuizmo::IsUsing();
    m_wasUsing = m_isUsing;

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
            glm::vec3 scale;
            glm::quat rotation;
            glm::vec3 translation;
            glm::vec3 skew;
            glm::vec4 perspective;

            if (glm::decompose(modelMat, scale, rotation, translation, skew, perspective))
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
