#pragma once

/// @file Gizmos.h
/// @brief ImGui-based translate/rotate/scale gizmos for the editor viewport.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/Mat4x4.h>
#include <Genesis/Core/Math/Vec3.h>
#include <Genesis/Core/Math/Quat.h>
#include <Genesis/Editor/EditorState.h>

namespace Genesis::ECS { class Registry; }
namespace Genesis::Runtime { struct EngineContext; }

namespace Genesis::Editor
{

struct EditorState;
struct EditorPreferences;
class SubMeshProxyStore;
class UndoRedoSystem;

/// @brief Renders and processes transform gizmos in the editor viewport.
///
/// Uses ImGuizmo-style line rendering within the viewport ImGui panel.
/// Supports translate, rotate, and scale operations in world or local space.
class Gizmos
{
public:
    Gizmos() = default;
    ~Gizmos() = default;

    /// @brief Renders gizmo for the selected entity and processes input.
    /// @param state   Editor state (selected entity, gizmo mode, etc.).
    /// @param registry ECS registry to read/write transforms.
    /// @param undoRedo Undo/redo system to record transform changes.
    /// @param view     Camera view matrix.
    /// @param proj     Camera projection matrix.
    /// @param vpX      Viewport position X on screen.
    /// @param vpY      Viewport position Y on screen.
    /// @param vpW      Viewport width.
    /// @param vpH      Viewport height.
    void Draw(EditorState& state,
              ECS::Registry& registry,
              Runtime::EngineContext& ctx,
              const EditorPreferences& preferences,
              SubMeshProxyStore& subMeshProxyStore,
              UndoRedoSystem& undoRedo,
              const Mat4x4& view,
              const Mat4x4& proj,
              f32 vpX, f32 vpY, f32 vpW, f32 vpH);

    /// @brief Returns true if the gizmo is currently being manipulated.
    [[nodiscard]] bool IsUsing() const { return m_isUsing; }

private:
    bool  m_isUsing       = false;
    bool  m_wasUsing      = false;
    Vec3  m_dragStartPos  = Vec3::Zero();
    Quat  m_dragStartRot  = Quat::Identity();
    Vec3  m_dragStartScl  = Vec3::One();
};

} // namespace Genesis::Editor
