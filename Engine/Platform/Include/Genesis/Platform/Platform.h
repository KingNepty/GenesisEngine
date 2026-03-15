#pragma once

/// @file Platform.h
/// @brief Platform facade composing Window, Input, Timer, FileSystem, and Threading.
/// @details Single entry point for all platform services. Constructed with an
///          allocator (for FileSystem buffers), initialized once, and shut down
///          in reverse order. Passed by reference to systems that need platform access.

#include <Genesis/Core/Types.h>
#include <Genesis/Platform/Timer.h>
#include <Genesis/Platform/Window.h>
#include <Genesis/Platform/Input.h>

namespace Genesis::Platform
{

/// @brief Configuration for platform initialization.
struct PlatformDesc
{
    WindowDesc window;   ///< Window creation parameters.
};

/// @brief Facade composing all platform subsystems.
///
/// Owns Timer, Window, and Input. FileSystem and Threading are stateless
/// (free-function based) and don't need to be owned here.
///
/// Usage:
/// @code
///     Platform platform;
///     platform.Initialize(PlatformDesc{ .window = { .width = 1920, .height = 1080 } });
///     while (!platform.GetWindow().ShouldClose())
///     {
///         platform.BeginFrame();
///         // ... game logic ...
///     }
///     platform.Shutdown();
/// @endcode
///
/// @note Not thread-safe. Should only be used from the main thread.
class Platform
{
public:
    /// @brief Constructs an uninitialized platform.
    Platform();

    // Non-copyable, non-movable
    Platform(const Platform&) = delete;
    Platform& operator=(const Platform&) = delete;
    Platform(Platform&&) = delete;
    Platform& operator=(Platform&&) = delete;

    ~Platform();

    /// @brief Initializes all platform subsystems (Timer, Window, Input).
    /// @param desc Platform configuration.
    /// @return true on success, false if any subsystem failed.
    [[nodiscard]] bool Initialize(const PlatformDesc& desc);

    /// @brief Shuts down all platform subsystems in reverse init order.
    void Shutdown();

    /// @brief Call at the start of each frame. Polls events, updates input, ticks timer.
    void BeginFrame();

    /// @brief Returns a reference to the Timer.
    [[nodiscard]] Timer& GetTimer();
    [[nodiscard]] const Timer& GetTimer() const;

    /// @brief Returns a reference to the Window.
    [[nodiscard]] Window& GetWindow();
    [[nodiscard]] const Window& GetWindow() const;

    /// @brief Returns a reference to the Input system.
    [[nodiscard]] Input& GetInput();
    [[nodiscard]] const Input& GetInput() const;

    /// @brief Returns true if the platform has been initialized.
    [[nodiscard]] bool IsInitialized() const;

private:
    Timer   m_timer;
    Window  m_window;
    Input   m_input;
    bool    m_isInitialized = false;
};

} // namespace Genesis::Platform
