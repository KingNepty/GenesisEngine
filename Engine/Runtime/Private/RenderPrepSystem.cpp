/// @file RenderPrepSystem.cpp
/// @brief Implementation of RenderPrepSystem — ECS camera extraction.
/// @details Queries active camera from ECS and caches view-projection for the
///          main thread to submit to the Renderer.

#include <Genesis/Runtime/RenderPrepSystem.h>

#include <Genesis/Core/Log/Log.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/ECS/CommandBuffer.h>
#include <Genesis/Scene/CameraComponent.h>
#include <Genesis/Scene/ActiveComponent.h>

namespace Genesis::Runtime
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Core;
} // anonymous namespace

RenderPrepSystem::RenderPrepSystem()
{
    SetName("RenderPrepSystem");

    // Declare read-only access to CameraComponent for scheduler conflict analysis.
    DeclareRead<Scene::CameraComponent>();
}

void RenderPrepSystem::Initialize()
{
    GEN_LOG_INFO(kLogCategory, "[RenderPrepSystem] Initialized");
}

void RenderPrepSystem::Shutdown()
{
    m_hasActiveCamera = false;
    m_cachedViewProjection = Mat4x4::Identity();
    GEN_LOG_INFO(kLogCategory, "[RenderPrepSystem] Shutdown");
}

void RenderPrepSystem::Update(
    [[maybe_unused]] f32 deltaTime,
    ECS::Registry& registry,
    [[maybe_unused]] ECS::CommandBuffer& commandBuffer)
{
    m_hasActiveCamera = false;

    ECS::Query<ECS::Read<Scene::CameraComponent>> query(registry);
    query.ForEachWithEntity([this, &registry](ECS::Entity entity, const Scene::CameraComponent& cam)
    {
        if (m_hasActiveCamera)
        {
            return;
        }

        if (!cam.isActive || !Scene::IsEntityActiveInHierarchy(entity, registry))
        {
            return;
        }

        m_cachedViewProjection = cam.camera.GetViewProjectionMatrix();
        m_hasActiveCamera = true;
    });
}

} // namespace Genesis::Runtime
