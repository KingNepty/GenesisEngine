/// @file Platform.cpp
/// @brief Platform facade implementation.

#include <Genesis/Platform/Platform.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Log/Log.h>

namespace Genesis::Platform
{

Platform::Platform()
    : m_timer()
    , m_window()
    , m_input()
    , m_isInitialized(false)
{
}

Platform::~Platform()
{
    if (m_isInitialized)
    {
        Shutdown();
    }
}

[[nodiscard]] bool Platform::Initialize(const PlatformDesc& desc)
{
    GEN_ASSERT(!m_isInitialized, "Platform already initialized");

    GEN_LOG_INFO(::Genesis::Core::Log::Category::Platform,
        "Initializing platform subsystems...");

    // 1. Timer (no dependencies)
    m_timer.Initialize();
    GEN_LOG_DEBUG(::Genesis::Core::Log::Category::Platform,
        "Timer initialized (frequency: %lld Hz)", m_timer.Frequency());

    // 2. Window (needs GLFW)
    if (!m_window.Initialize(desc.window))
    {
        GEN_LOG_FATAL(::Genesis::Core::Log::Category::Platform,
            "Failed to initialize Window");
        return false;
    }

    // 3. Input (needs GLFW window)
    m_input.Initialize(m_window.GetGLFWWindow());

    m_isInitialized = true;

    GEN_LOG_INFO(::Genesis::Core::Log::Category::Platform,
        "Platform initialized successfully");

    return true;
}

void Platform::Shutdown()
{
    if (!m_isInitialized)
    {
        return;
    }

    GEN_LOG_INFO(::Genesis::Core::Log::Category::Platform,
        "Shutting down platform subsystems...");

    // Reverse initialization order
    m_input.Shutdown();
    m_window.Shutdown();
    // Timer has no shutdown

    m_isInitialized = false;

    GEN_LOG_INFO(::Genesis::Core::Log::Category::Platform,
        "Platform shut down");
}

void Platform::BeginFrame()
{
    GEN_ASSERT(m_isInitialized, "Platform not initialized");

    // 1. Poll OS events (keyboard, mouse, window events)
    m_window.PollEvents();

    // 2. Update input state from polled events
    m_input.Update();

    // 3. Tick timer to compute delta time
    m_timer.Tick();
}

[[nodiscard]] Timer& Platform::GetTimer()
{
    return m_timer;
}

[[nodiscard]] const Timer& Platform::GetTimer() const
{
    return m_timer;
}

[[nodiscard]] Window& Platform::GetWindow()
{
    return m_window;
}

[[nodiscard]] const Window& Platform::GetWindow() const
{
    return m_window;
}

[[nodiscard]] Input& Platform::GetInput()
{
    return m_input;
}

[[nodiscard]] const Input& Platform::GetInput() const
{
    return m_input;
}

[[nodiscard]] bool Platform::IsInitialized() const
{
    return m_isInitialized;
}

} // namespace Genesis::Platform
