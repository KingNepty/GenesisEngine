#pragma once

/// @file EngineContext.h
/// @brief Non-global container for all engine systems.
/// @details EngineContext is the sole composition point for the engine (R-ARCH-10).
///          Created on the stack in main(), passed by reference to all systems.
///          No singletons. No service locators. All dependencies explicit.
///
///          Ownership: EngineContext does NOT own systems. Systems are constructed
///          on the stack or via explicit allocators in main(), and their pointers
///          are stored here for convenience. Lifetime is managed by the caller.

#include <Genesis/Core/Types.h>
#include <Genesis/Asset/AssetHandle.h>

// Forward declarations — no heavy includes in this header.
namespace Genesis::Core::Memory
{
class Allocator;
class FrameAllocator;
class SystemAllocator;
} // namespace Genesis::Core::Memory

namespace Genesis::Platform
{
class Platform;
class Window;
class Input;
class Timer;
} // namespace Genesis::Platform

namespace Genesis::Jobs
{
class JobSystem;
} // namespace Genesis::Jobs

namespace Genesis::ECS
{
class Registry;
class SystemScheduler;
} // namespace Genesis::ECS

namespace Genesis::Render
{
class Renderer;
} // namespace Genesis::Render

namespace Genesis::Scene
{
class CameraSystem;
} // namespace Genesis::Scene

namespace Genesis::Asset
{
class AssetDatabase;
class AssetRegistry;
class AssetLoader;
class AssetImporter;
} // namespace Genesis::Asset

namespace Genesis::Platform
{
class FileWatcher;
} // namespace Genesis::Platform

namespace Genesis::Runtime
{

struct EngineConfig;
class DebugOverlay;
class FlyCamera;
class RenderPrepSystem;

/// @brief Non-global container referencing all engine subsystems.
///
/// Created on the stack in main(). Passed by reference to all systems
/// that need access to other systems. This is the ONLY composition point
/// in the engine — no singletons, no service locators (R-ARCH-01, R-ARCH-02).
///
/// @note EngineContext does NOT own anything. It holds non-owning pointers.
///       Lifetime of all systems is managed by the code that creates them
///       (typically main() or ModuleManager).
struct EngineContext
{
    // ── Configuration ───────────────────────────────────────────────────
    EngineConfig*                         config      = nullptr;

    // ── Memory ──────────────────────────────────────────────────────────
    Core::Memory::SystemAllocator*        systemAllocator = nullptr;
    Core::Memory::FrameAllocator*         frameAllocator  = nullptr;

    // ── Platform ────────────────────────────────────────────────────────
    Platform::Platform*                   platform   = nullptr;

    // ── Job System ──────────────────────────────────────────────────────
    Jobs::JobSystem*                      jobSystem  = nullptr;

    // ── ECS ─────────────────────────────────────────────────────────────
    ECS::Registry*                        registry   = nullptr;
    ECS::SystemScheduler*                 scheduler  = nullptr;

    // ── Renderer ────────────────────────────────────────────────────────
    Render::Renderer*                     renderer   = nullptr;

    // ── Assets ──────────────────────────────────────────────────────────
    Asset::AssetDatabase*                 assetDatabase = nullptr;
    Asset::AssetRegistry*                 assetRegistry = nullptr;
    Asset::AssetLoader*                   assetLoader = nullptr;
    Asset::AssetImporter*                 assetImporter = nullptr;
    const char*                           projectRootPath = nullptr;
    Asset::AssetHandleBase                demoTextureHandle = Asset::AssetHandleBase::Invalid();
    Asset::AssetHandleBase                demoMeshHandle = Asset::AssetHandleBase::Invalid();
    Asset::AssetHandleBase                cubeMeshHandle = Asset::AssetHandleBase::Invalid();
    Asset::AssetHandleBase                planeMeshHandle = Asset::AssetHandleBase::Invalid();
    Asset::AssetHandleBase                terrainMeshHandle = Asset::AssetHandleBase::Invalid();
    Asset::AssetHandleBase                sphereMeshHandle = Asset::AssetHandleBase::Invalid();
    Asset::AssetHandleBase                cylinderMeshHandle = Asset::AssetHandleBase::Invalid();
    Asset::AssetHandleBase                coneMeshHandle = Asset::AssetHandleBase::Invalid();
    Asset::AssetHandleBase                capsuleMeshHandle = Asset::AssetHandleBase::Invalid();
    Asset::AssetHandleBase                gridMeshHandle = Asset::AssetHandleBase::Invalid();
    bool                                  demoTextureParsed = false;
    bool                                  demoMeshParsed = false;

    // ── Debug ───────────────────────────────────────────────────────────
    DebugOverlay*                         debugOverlay = nullptr;
    FlyCamera*                            flyCamera    = nullptr;
    RenderPrepSystem*                     renderPrepSystem = nullptr;

    // ── Scene ────────────────────────────────────────────────────────────
    Scene::CameraSystem*                  cameraSystem = nullptr;

    // ── File Watching ────────────────────────────────────────────────────
    Platform::FileWatcher*                fileWatcher = nullptr;

    // ── Convenience Accessors ───────────────────────────────────────────

    /// @brief Returns the platform timer.
    [[nodiscard]] Platform::Timer& GetTimer() const;

    /// @brief Returns the platform window.
    [[nodiscard]] Platform::Window& GetWindow() const;

    /// @brief Returns the platform input system.
    [[nodiscard]] Platform::Input& GetInput() const;
};

} // namespace Genesis::Runtime
