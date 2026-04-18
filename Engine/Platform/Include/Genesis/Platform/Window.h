#pragma once

/// @file Window.h
/// @brief Platform-independent window creation and management.
/// @details Creates a window using GLFW. Returns an opaque WindowHandle for
///          use by the Renderer (to create a Vulkan surface). The Window does
///          NOT own input — Input reads events independently.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/String/StringView.h>

// Forward-declare GLFW window to avoid exposing GLFW in the public header
struct GLFWwindow;

namespace Genesis::Platform
{

/// @brief Opaque handle to a native window.
///
/// Wraps the underlying GLFW window pointer. The Renderer uses this to
/// create a Vulkan surface without depending on GLFW directly.
struct WindowHandle
{
    void* nativeHandle = nullptr;  ///< Platform-specific window handle.
    GLFWwindow* glfwWindow = nullptr;  ///< GLFW window pointer (for internal use).
};

/// @brief Configuration for window creation.
struct WindowDesc
{
    u32         width      = 1280;   ///< Initial window width in pixels.
    u32         height     = 720;    ///< Initial window height in pixels.
    StringView  title      = "Genesis";  ///< Window title string.
    bool        fullscreen = false;  ///< Start in fullscreen mode.
    bool        resizable  = true;   ///< Allow user to resize.
    bool        centered   = true;   ///< Center the window on the primary monitor.
};

/// @brief Platform window for rendering and input.
///
/// GLFW-based window implementation. Creates a window suitable for Vulkan
/// rendering (no OpenGL context). Manages window lifecycle and event polling.
///
/// @note Only one Window instance per application is currently supported.
class Window
{
public:
    /// @brief Cursor capture mode.
    enum class MouseCaptureMode : u8
    {
        Released, ///< Normal visible cursor, no relative lock.
        Captured, ///< Hidden relative cursor locked to window (no screen bounds).
    };

    /// @brief Constructs an uninitialized window.
    Window();

    // Non-copyable, non-movable
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;
    Window(Window&&) = delete;
    Window& operator=(Window&&) = delete;

    ~Window();

    /// @brief Creates and shows the window.
    /// @param desc Window configuration.
    /// @return true on success, false on failure.
    [[nodiscard]] bool Initialize(const WindowDesc& desc);

    /// @brief Destroys the window and releases resources.
    void Shutdown();

    /// @brief Polls OS events (must be called each frame from the main thread).
    void PollEvents();

    /// @brief Returns true if the user requested the window to close.
    [[nodiscard]] bool ShouldClose() const;

    /// @brief Returns the current window width in pixels.
    [[nodiscard]] u32 Width() const;

    /// @brief Returns the current window height in pixels.
    [[nodiscard]] u32 Height() const;

    /// @brief Returns the framebuffer width in pixels (may differ from window size on HiDPI).
    [[nodiscard]] u32 FramebufferWidth() const;

    /// @brief Returns the framebuffer height in pixels.
    [[nodiscard]] u32 FramebufferHeight() const;

    /// @brief Returns true if the window has been minimized / iconified.
    [[nodiscard]] bool IsMinimized() const;

    /// @brief Returns true if the window currently has input focus.
    [[nodiscard]] bool IsFocused() const;

    /// @brief Returns the window handle for Renderer/Vulkan surface creation.
    [[nodiscard]] const WindowHandle& Handle() const;

    /// @brief Returns the underlying GLFW window pointer (for Input module).
    [[nodiscard]] GLFWwindow* GetGLFWWindow() const;

    /// @brief Sets the window title.
    /// @param title New title string.
    void SetTitle(StringView title);

    /// @brief Requests the window to close (sets the close flag).
    void RequestClose();

    /// @brief Sets cursor capture/relative mouse mode for gameplay camera control.
    /// @param mode Capture state to apply.
    void SetMouseCaptureMode(MouseCaptureMode mode);

    /// @brief Returns current cursor capture mode.
    [[nodiscard]] MouseCaptureMode GetMouseCaptureMode() const;

private:
    WindowHandle m_handle;
    u32          m_width           = 0;
    u32          m_height          = 0;
    u32          m_framebufferWidth  = 0;
    u32          m_framebufferHeight = 0;
    MouseCaptureMode m_mouseCaptureMode = MouseCaptureMode::Released;
    bool         m_isInitialized   = false;

    /// @brief GLFW framebuffer resize callback (static, forwarded via user pointer).
    static void FramebufferResizeCallback(GLFWwindow* window, int width, int height);

    /// @brief GLFW window resize callback.
    static void WindowResizeCallback(GLFWwindow* window, int width, int height);
};

} // namespace Genesis::Platform
