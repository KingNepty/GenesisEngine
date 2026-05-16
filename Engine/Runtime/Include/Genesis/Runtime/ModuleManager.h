#pragma once

/// @file ModuleManager.h
/// @brief Module initialization and shutdown in dependency order.
/// @details Manages the lifecycle of all engine subsystems. Initializes
///          systems in dependency order (leaves first) and shuts them down
///          in reverse order. Populates an EngineContext with references to
///          all live systems.
///
///          The ModuleManager owns the system objects (stack-allocated internally
///          or via explicit allocators). EngineContext holds non-owning references.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Memory/SystemAllocator.h>
#include <Genesis/Core/Memory/FrameAllocator.h>
#include <Genesis/Platform/Platform.h>
#include <Genesis/JobSystem/JobSystem.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/SystemScheduler.h>
#include <Genesis/Renderer/Renderer.h>
#include <Genesis/Asset/AssetHandle.h>
#include <Genesis/Asset/AssetRegistry.h>
#include <Genesis/Asset/AssetLoader.h>
#include <Genesis/Runtime/EngineConfig.h>
#include <Genesis/Runtime/EngineContext.h>
#include <Genesis/Runtime/DebugOverlay.h>
#include <Genesis/Runtime/FlyCamera.h>
#include <Genesis/Scene/CameraSystem.h>

#include <string>

namespace Genesis::Runtime
{

/// @brief Manages initialization and shutdown of all engine subsystems.
///
/// Systems are constructed and owned by the ModuleManager. They are initialized
/// in dependency order and shut down in reverse order. The populated
/// EngineContext provides non-owning references for the rest of the engine.
///
/// Usage:
///   ModuleManager modules;
///   EngineContext ctx = modules.Initialize(config);
///   // ... run main loop using ctx ...
///   modules.Shutdown();
class ModuleManager
{
public:
    ModuleManager() = default;
    ~ModuleManager() = default;

    ModuleManager(const ModuleManager&) = delete;
    ModuleManager& operator=(const ModuleManager&) = delete;
    ModuleManager(ModuleManager&&) = delete;
    ModuleManager& operator=(ModuleManager&&) = delete;

    /// @brief Initializes all engine subsystems in dependency order.
    /// @param config Engine startup configuration.
    /// @return Populated EngineContext with references to all live systems.
    ///
    /// Initialization order:
    ///   1. SystemAllocator (memory tracking)
    ///   2. FrameAllocator (frame-temporary memory)
    ///   3. Platform (window, input, timer)
    ///   4. JobSystem (worker threads)
    ///   5. Renderer (Vulkan backend)
    ///   6. ECS Registry (entity/component storage)
    ///   7. SystemScheduler (parallel ECS system execution)
    [[nodiscard]] EngineContext Initialize(EngineConfig& config);

    /// @brief Shuts down all engine subsystems in reverse initialization order.
    ///
    /// After calling Shutdown(), the EngineContext returned from Initialize()
    /// is no longer valid. All system pointers become dangling.
    void Shutdown();

    /// @brief Returns true if the module manager has been initialized.
    [[nodiscard]] bool IsInitialized() const { return m_isInitialized; }

private:
    bool m_isInitialized = false;

    // ── Owned Systems (constructed in order, destroyed in reverse) ───────

    // Memory
    Core::Memory::SystemAllocator m_systemAllocator;
    u8*                           m_frameBufferA  = nullptr;
    u8*                           m_frameBufferB  = nullptr;
    Core::Memory::FrameAllocator* m_frameAllocator = nullptr;

    // Platform
    Platform::Platform m_platform;

    // Job System
    Jobs::JobSystem m_jobSystem;

    // Assets
    Asset::AssetRegistry* m_assetRegistry = nullptr;
    Asset::AssetLoader*   m_assetLoader = nullptr;
    Asset::AssetHandleBase m_demoTextureHandle = Asset::AssetHandleBase::Invalid();
    Asset::AssetHandleBase m_demoMeshHandle = Asset::AssetHandleBase::Invalid();
    Asset::AssetHandleBase m_cubeMeshHandle = Asset::AssetHandleBase::Invalid();
    Asset::AssetHandleBase m_planeMeshHandle = Asset::AssetHandleBase::Invalid();
    Asset::AssetHandleBase m_terrainMeshHandle = Asset::AssetHandleBase::Invalid();
    Asset::AssetHandleBase m_sphereMeshHandle = Asset::AssetHandleBase::Invalid();
    Asset::AssetHandleBase m_cylinderMeshHandle = Asset::AssetHandleBase::Invalid();
    Asset::AssetHandleBase m_coneMeshHandle = Asset::AssetHandleBase::Invalid();
    Asset::AssetHandleBase m_capsuleMeshHandle = Asset::AssetHandleBase::Invalid();
    Asset::AssetHandleBase m_gridMeshHandle = Asset::AssetHandleBase::Invalid();

    // Renderer
    Render::Renderer m_renderer;

    // ECS
    ECS::Registry*        m_registry  = nullptr;
    ECS::SystemScheduler* m_scheduler = nullptr;

    // Debug
    DebugOverlay m_debugOverlay;
    FlyCamera    m_flyCamera;

    // Scene
    Scene::CameraSystem m_cameraSystem;

    std::string m_projectRootPath{};
};

} // namespace Genesis::Runtime
