/// @file CameraSystem.cpp
/// @brief Implementation of CameraSystem — active camera query.

#include <Genesis/Scene/CameraSystem.h>
#include <Genesis/Scene/CameraComponent.h>

#include <Genesis/Core/Log/Log.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/ECS/CommandBuffer.h>

namespace Genesis::Scene
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Core;
} // anonymous namespace

CameraSystem::CameraSystem()
{
    SetName("CameraSystem");

    // Declare read access to CameraComponent for scheduler conflict analysis.
    DeclareRead<CameraComponent>();
}

void CameraSystem::Initialize()
{
    GEN_LOG_INFO(kLogCategory, "[CameraSystem] Initialized");
}

void CameraSystem::Shutdown()
{
    m_activeCamera    = nullptr;
    m_activeCameraMut = nullptr;
    GEN_LOG_INFO(kLogCategory, "[CameraSystem] Shutdown");
}

void CameraSystem::Update(
    [[maybe_unused]] f32 deltaTime,
    ECS::Registry& registry,
    [[maybe_unused]] ECS::CommandBuffer& commandBuffer)
{
    // Reset active camera each frame — re-query.
    m_activeCamera    = nullptr;
    m_activeCameraMut = nullptr;

    // Query all entities with CameraComponent.
    // Use Write<> access to get non-const references (we need mutable pointer).
    ECS::Query<ECS::Write<CameraComponent>> query(registry);
    query.ForEach([this](CameraComponent& cam)
    {
        if (cam.isActive && m_activeCamera == nullptr)
        {
            m_activeCamera    = &cam.camera;
            m_activeCameraMut = &cam.camera;
        }
    });
}

} // namespace Genesis::Scene
