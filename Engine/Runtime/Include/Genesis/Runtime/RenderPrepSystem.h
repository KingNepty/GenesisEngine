#pragma once

/// @file RenderPrepSystem.h
/// @brief ECS-to-Renderer bridge — extracts camera data for rendering.
/// @details The RenderPrepSystem runs as an ECS system via the SystemScheduler.
///          It queries the active camera (CameraComponent) and caches the latest
///          view-projection matrix. The main thread consumes this cache and pushes
///          it to the Renderer before drawing.
///
///          This preserves R-ARCH-06 and R-THREAD-10: ECS extraction may run in
///          scheduler jobs, but Renderer interaction stays on the main thread.

#include <Genesis/Core/Types.h>
#include <Genesis/ECS/System.h>
#include <Genesis/Scene/CameraComponent.h>

namespace Genesis::Runtime
{

/// @brief Extracts and caches active ECS camera data each frame.
///
/// Reads CameraComponent entities and caches the active camera's view-projection
/// matrix. Renderer submission is intentionally NOT done here because this system
/// can execute on worker threads.
///
/// Registered as an ECS system with the SystemScheduler. Declares
/// read-only access to CameraComponent.
///
/// Usage:
/// @code
///   RenderPrepSystem renderPrep;
///   scheduler.RegisterSystem(&renderPrep);
///   scheduler.Build();
///   // ... runs during scheduler.Execute() to update camera cache ...
///   // main thread:
///   // if (renderPrep.HasActiveCamera()) { renderer.SetViewProjection(renderPrep.GetCachedViewProjection()); }
///   renderPrep.Shutdown();
/// @endcode
class RenderPrepSystem final : public ECS::System
{
public:
    RenderPrepSystem();

    void Initialize() override;
    void Shutdown() override;
    void Update(f32 deltaTime, ECS::Registry& registry, ECS::CommandBuffer& commandBuffer) override;

    /// @brief Returns true if an active ECS camera was found in the latest update.
    [[nodiscard]] bool HasActiveCamera() const { return m_hasActiveCamera; }

    /// @brief Returns the cached active camera view-projection matrix.
    /// @note Only valid if HasActiveCamera() is true.
    [[nodiscard]] const Mat4x4& GetCachedViewProjection() const { return m_cachedViewProjection; }

private:
    bool   m_hasActiveCamera = false;
    Mat4x4 m_cachedViewProjection = Mat4x4::Identity();
};

} // namespace Genesis::Runtime
