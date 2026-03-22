#pragma once

/// @file MainLoop.h
/// @brief Engine main loop with fixed + variable timestep.
/// @details Implements the standard game loop pattern:
///          PollInput → FixedUpdate(dt) → Update(dt) → RenderPrep → Render → Present
///
///          Fixed update runs at a stable rate (default 60Hz) for physics and
///          gameplay. Variable update runs once per frame for animation, cameras,
///          and UI. Render preparation extracts data from ECS for the renderer.
///
///          Accumulator-based fixed timestep prevents spiral of death via
///          configurable max steps per frame.

#include <Genesis/Core/Types.h>
#include <Genesis/Asset/AssetRegistry.h>
#include <Genesis/Asset/GenaFormat.h>
#include <Genesis/Core/Containers/Span.h>

#include <unordered_map>

namespace Genesis::Runtime
{

struct EngineContext;

/// @brief Drives the engine each frame: input, fixed update, variable update, render.
///
/// Usage:
///   MainLoop loop;
///   loop.Initialize(ctx);
///   loop.Run();   // blocks until ShouldQuit
///   loop.Shutdown();
///
/// The loop calls ECS SystemScheduler for updates, and Renderer for rendering.
/// Frame-temporary allocations are reset each frame via FrameAllocator.
class MainLoop
{
public:
    MainLoop() = default;
    ~MainLoop() = default;

    MainLoop(const MainLoop&) = delete;
    MainLoop& operator=(const MainLoop&) = delete;
    MainLoop(MainLoop&&) = delete;
    MainLoop& operator=(MainLoop&&) = delete;

    /// @brief Initializes the main loop with the engine context.
    /// @param ctx Engine context containing all subsystem references.
    void Initialize(EngineContext& ctx);

    /// @brief Runs the main loop until quit is requested.
    /// @details Blocks the calling thread. Returns when the window is closed
    ///          or RequestQuit() is called.
    void Run();

    /// @brief Shuts down the main loop.
    void Shutdown();

    /// @brief Requests the main loop to stop at the end of the current frame.
    void RequestQuit();

    /// @brief Returns true if the main loop is currently running.
    [[nodiscard]] bool IsRunning() const { return m_isRunning; }

    /// @brief Returns the number of frames completed so far.
    [[nodiscard]] u64 GetFrameCount() const { return m_frameCount; }

private:
    struct MeshViewCacheEntry
    {
        Asset::AssetLoadState lastObservedState = Asset::AssetLoadState::Unloaded;
        bool                  loadedParseResolved = false;
        bool                  valid = false;
        u32                   vertexCount = 0;
        u32                   indexCount = 0;
        u32                   vertexStride = 0;
        u32                   indexElementSize = 0;
        Span<const u8>        dependencies{};
        u32                   dependencyCount = 0;
        Span<const u8>        vertexData{};
        Span<const u8>        indexData{};
        Span<const u8>        subMeshData{};
        u32                   subMeshCount = 0;
        u32                   subMeshStride = 0;
        bool                  hasWindMask = false;
        Asset::GenaWindDistribution windDistribution = Asset::GenaWindDistribution::None;
    };

    [[nodiscard]] bool TryGetCachedMeshView(Asset::AssetHandleBase handle, MeshViewCacheEntry& outMesh);
    void ClearMeshViewCache();

    EngineContext* m_ctx        = nullptr;
    bool           m_isRunning  = false;
    bool           m_quitRequested = false;
    u64            m_frameCount = 0;
    f64            m_accumulator = 0.0;
    u32            m_lastFramebufferWidth  = 0;
    u32            m_lastFramebufferHeight = 0;
    std::unordered_map<u64, MeshViewCacheEntry> m_meshViewCache{};
};

} // namespace Genesis::Runtime
