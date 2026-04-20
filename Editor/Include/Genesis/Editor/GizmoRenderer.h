#pragma once

/// @file GizmoRenderer.h
/// @brief World-space editor icon overlay renderer for viewport gizmo sprites.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/Mat4x4.h>
#include <Genesis/ECS/Entity.h>

#include <filesystem>

namespace Genesis::ECS { class Registry; }
namespace Genesis::Render { class Renderer; }

namespace Genesis::Editor
{

struct EditorState;

class GizmoRenderer
{
public:
    GizmoRenderer() = default;
    ~GizmoRenderer() = default;

    GizmoRenderer(const GizmoRenderer&) = delete;
    GizmoRenderer& operator=(const GizmoRenderer&) = delete;

    [[nodiscard]] bool Initialize(Render::Renderer& renderer, const std::filesystem::path& projectRoot);
    void Shutdown();

    [[nodiscard]] bool HandleViewportInput(ECS::Registry& registry,
                                           const Mat4x4& viewProjection,
                                           EditorState& state,
                                           bool allowLeftClickSelection);

    void Draw(ECS::Registry& registry,
              const Mat4x4& viewProjection,
              const EditorState& state) const;

private:
    struct IconHandle
    {
        void* textureId = nullptr;
        bool  valid = false;
    };

    [[nodiscard]] bool LoadIcon(Render::Renderer& renderer,
                                const std::filesystem::path& iconPath,
                                IconHandle& outIcon);

    [[nodiscard]] bool IsInitialized() const { return m_initialized; }

    bool m_initialized = false;

    IconHandle m_cameraIcon{};
    IconHandle m_lightIcon{};
    IconHandle m_particleIcon{};
    IconHandle m_spawnPointIcon{};
    IconHandle m_audioIcon{};
    ECS::Entity m_hoveredEntity = ECS::Entity::Invalid();
};

} // namespace Genesis::Editor
