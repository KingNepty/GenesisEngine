#pragma once

/// @file EngineConfig.h
/// @brief Engine startup configuration loaded from file or command-line.
/// @details EngineConfig aggregates all tunable engine parameters into a
///          single POD struct. Loaded from a config file at startup, with
///          optional command-line overrides. Passed to EngineContext for
///          system initialization.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/String/StringView.h>

namespace Genesis::Runtime
{

/// @brief Engine-wide startup configuration.
///
/// All fields have sensible defaults. The engine is fully functional with
/// default configuration. Load from file via LoadFromFile(), override
/// individual settings via ApplyCommandLineOverrides().
///
/// @note This is a POD-like struct. No virtual functions, no allocations.
struct EngineConfig
{
    // ── Window ──────────────────────────────────────────────────────────
    u32  windowWidth      = 1280;
    u32  windowHeight     = 720;
    bool windowFullscreen = false;
    bool windowResizable  = true;
    bool windowCentered   = true;

    // ── Renderer ────────────────────────────────────────────────────────
    bool rendererVsync            = true;
    u32  maxFramesInFlight        = 3;
    bool rendererValidationLayers = true;   ///< Enable Vulkan validation (debug).
    bool enableImGui              = true;   ///< Enable ImGui backend + overlay.

    // ── Job System ──────────────────────────────────────────────────────
    u32  workerThreadCount = 0;     ///< 0 = auto-detect (hardware_concurrency - 2).
    u32  jobPoolCapacity   = 4096;
    u32  jobQueueCapacity  = 1024;

    // ── Memory ──────────────────────────────────────────────────────────
    usize frameAllocatorSize = 16 * 1024 * 1024;   ///< Per-buffer size (16MB default).

    // ── Timing ──────────────────────────────────────────────────────────
    f64  fixedTimestep  = 1.0 / 60.0;  ///< Fixed update rate in seconds (60 Hz).
    u32  maxFixedStepsPerFrame = 5;     ///< Cap fixed updates to prevent spiral of death.

    // ── Application ─────────────────────────────────────────────────────
    const char* windowTitle   = "Genesis";
    const char* configPath    = "engine.cfg";
    const char* startupScenePath = "default.gscene";

    // ── Factory ─────────────────────────────────────────────────────────

    /// @brief Loads configuration from a file. Falls back to defaults on failure.
    /// @param filePath Path to the config file.
    /// @return Configuration with values loaded from file (or defaults).
    [[nodiscard]] static EngineConfig LoadFromFile(const char* filePath);

    /// @brief Applies command-line overrides to the configuration.
    /// @param argc Argument count from main().
    /// @param argv Argument values from main().
    ///
    /// Supported flags:
    ///   --width=N       Window width
    ///   --height=N      Window height
    ///   --fullscreen    Enable fullscreen
    ///   --no-vsync      Disable vsync
    ///   --no-imgui      Disable ImGui backend and overlay
    ///   --workers=N     Worker thread count
    ///   --scene=PATH    Startup scene file path
    ///   --no-validation Disable Vulkan validation layers
    void ApplyCommandLineOverrides(int argc, char* argv[]);
};

} // namespace Genesis::Runtime
