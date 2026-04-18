/// @file Window.cpp
/// @brief GLFW-based window implementation.

#include <Genesis/Platform/Window.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Log/Log.h>

#define GLFW_INCLUDE_NONE  // Don't include OpenGL headers
#include <GLFW/glfw3.h>

#if defined(GEN_PLATFORM_WINDOWS)
    #define GLFW_EXPOSE_NATIVE_WIN32
    #include <GLFW/glfw3native.h>
#endif

namespace Genesis::Platform
{

// ── Static GLFW State ───────────────────────────────────────────────────────

namespace
{
    bool s_glfwInitialized = false;
    i32  s_glfwWindowCount = 0;

    void GlfwErrorCallback(int errorCode, const char* description)
    {
        GEN_LOG_ERROR(::Genesis::Core::Log::Category::Platform,
            "GLFW Error [%d]: %s", errorCode, description);
    }
} // anonymous namespace

// ── Callbacks ───────────────────────────────────────────────────────────────

void Window::FramebufferResizeCallback(GLFWwindow* window, int width, int height)
{
    auto* self = static_cast<Window*>(glfwGetWindowUserPointer(window));
    if (self)
    {
        self->m_framebufferWidth  = static_cast<u32>(width);
        self->m_framebufferHeight = static_cast<u32>(height);
    }
}

void Window::WindowResizeCallback(GLFWwindow* window, int width, int height)
{
    auto* self = static_cast<Window*>(glfwGetWindowUserPointer(window));
    if (self)
    {
        self->m_width  = static_cast<u32>(width);
        self->m_height = static_cast<u32>(height);
    }
}

// ── Window Implementation ───────────────────────────────────────────────────

Window::Window()
    : m_handle{}
    , m_width(0)
    , m_height(0)
    , m_framebufferWidth(0)
    , m_framebufferHeight(0)
    , m_mouseCaptureMode(MouseCaptureMode::Released)
    , m_isInitialized(false)
{
}

Window::~Window()
{
    if (m_isInitialized)
    {
        Shutdown();
    }
}

[[nodiscard]] bool Window::Initialize(const WindowDesc& desc)
{
    GEN_ASSERT(!m_isInitialized, "Window already initialized");

    // Initialize GLFW (once globally)
    if (!s_glfwInitialized)
    {
        glfwSetErrorCallback(GlfwErrorCallback);

        if (!glfwInit())
        {
            GEN_LOG_FATAL(::Genesis::Core::Log::Category::Platform,
                "Failed to initialize GLFW");
            return false;
        }
        s_glfwInitialized = true;

        GEN_LOG_INFO(::Genesis::Core::Log::Category::Platform,
            "GLFW initialized: %s", glfwGetVersionString());
    }

    // No OpenGL context — we use Vulkan
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_RESIZABLE, desc.resizable ? GLFW_TRUE : GLFW_FALSE);

    // Create window
    GLFWmonitor* monitor = desc.fullscreen ? glfwGetPrimaryMonitor() : nullptr;
    GLFWwindow* glfwWindow = glfwCreateWindow(
        static_cast<int>(desc.width),
        static_cast<int>(desc.height),
        desc.title.Data() ? desc.title.Data() : "Genesis",
        monitor,
        nullptr);

    if (!glfwWindow)
    {
        GEN_LOG_FATAL(::Genesis::Core::Log::Category::Platform,
            "Failed to create GLFW window");
        return false;
    }

    // Ensure close state is clean for newly created windows.
    glfwSetWindowShouldClose(glfwWindow, GLFW_FALSE);

    // Center window on primary monitor
    if (desc.centered && !desc.fullscreen)
    {
        const GLFWvidmode* mode = glfwGetVideoMode(glfwGetPrimaryMonitor());
        if (mode)
        {
            int posX = (mode->width  - static_cast<int>(desc.width))  / 2;
            int posY = (mode->height - static_cast<int>(desc.height)) / 2;
            glfwSetWindowPos(glfwWindow, posX, posY);
        }
    }

    // Store self-pointer for callbacks
    glfwSetWindowUserPointer(glfwWindow, this);
    glfwSetFramebufferSizeCallback(glfwWindow, FramebufferResizeCallback);
    glfwSetWindowSizeCallback(glfwWindow, WindowResizeCallback);

    // Query actual sizes
    int w, h;
    glfwGetWindowSize(glfwWindow, &w, &h);
    m_width  = static_cast<u32>(w);
    m_height = static_cast<u32>(h);

    int fw, fh;
    glfwGetFramebufferSize(glfwWindow, &fw, &fh);
    m_framebufferWidth  = static_cast<u32>(fw);
    m_framebufferHeight = static_cast<u32>(fh);

    // Set up window handle
    m_handle.glfwWindow = glfwWindow;

#if defined(GEN_PLATFORM_WINDOWS)
    m_handle.nativeHandle = static_cast<void*>(glfwGetWin32Window(glfwWindow));
#else
    m_handle.nativeHandle = nullptr; // TODO(platform): Linux/X11/Wayland native handle
#endif

    m_isInitialized = true;
    m_mouseCaptureMode = MouseCaptureMode::Released;
    ++s_glfwWindowCount;

    GEN_LOG_INFO(::Genesis::Core::Log::Category::Platform,
        "Window created: %ux%u (fb: %ux%u)", m_width, m_height,
        m_framebufferWidth, m_framebufferHeight);

    return true;
}

void Window::Shutdown()
{
    if (!m_isInitialized)
    {
        return;
    }

    if (m_handle.glfwWindow)
    {
        glfwDestroyWindow(m_handle.glfwWindow);
        m_handle.glfwWindow = nullptr;
        m_handle.nativeHandle = nullptr;
        --s_glfwWindowCount;
    }

    // Terminate GLFW when last window is destroyed
    if (s_glfwWindowCount <= 0 && s_glfwInitialized)
    {
        glfwTerminate();
        s_glfwInitialized = false;
        GEN_LOG_INFO(::Genesis::Core::Log::Category::Platform,
            "GLFW terminated");
    }

    m_isInitialized = false;
    m_width = 0;
    m_height = 0;
    m_framebufferWidth = 0;
    m_framebufferHeight = 0;
    m_mouseCaptureMode = MouseCaptureMode::Released;

    GEN_LOG_DEBUG(::Genesis::Core::Log::Category::Platform,
        "Window destroyed");
}

void Window::PollEvents()
{
    GEN_ASSERT(m_isInitialized, "Window not initialized");
    glfwPollEvents();
}

[[nodiscard]] bool Window::ShouldClose() const
{
    if (!m_isInitialized || !m_handle.glfwWindow)
    {
        return true;
    }
    return glfwWindowShouldClose(m_handle.glfwWindow) != 0;
}

[[nodiscard]] u32 Window::Width() const
{
    return m_width;
}

[[nodiscard]] u32 Window::Height() const
{
    return m_height;
}

[[nodiscard]] u32 Window::FramebufferWidth() const
{
    return m_framebufferWidth;
}

[[nodiscard]] u32 Window::FramebufferHeight() const
{
    return m_framebufferHeight;
}

[[nodiscard]] bool Window::IsMinimized() const
{
    return m_isInitialized && m_handle.glfwWindow &&
           glfwGetWindowAttrib(m_handle.glfwWindow, GLFW_ICONIFIED);
}

[[nodiscard]] bool Window::IsFocused() const
{
    return m_isInitialized && m_handle.glfwWindow &&
           glfwGetWindowAttrib(m_handle.glfwWindow, GLFW_FOCUSED);
}

[[nodiscard]] const WindowHandle& Window::Handle() const
{
    return m_handle;
}

[[nodiscard]] GLFWwindow* Window::GetGLFWWindow() const
{
    return m_handle.glfwWindow;
}

void Window::SetTitle(StringView title)
{
    GEN_ASSERT(m_isInitialized, "Window not initialized");
    // GLFW requires null-terminated string; StringView title.Data() should be
    // null-terminated when constructed from a string literal or String.
    if (m_handle.glfwWindow && title.Data())
    {
        glfwSetWindowTitle(m_handle.glfwWindow, title.Data());
    }
}

void Window::RequestClose()
{
    if (m_handle.glfwWindow)
    {
        glfwSetWindowShouldClose(m_handle.glfwWindow, GLFW_TRUE);
    }
}

void Window::SetMouseCaptureMode(MouseCaptureMode mode)
{
    if (!m_isInitialized || m_handle.glfwWindow == nullptr)
    {
        return;
    }

    if (m_mouseCaptureMode == mode)
    {
        return;
    }

    if (mode == MouseCaptureMode::Captured)
    {
        glfwSetInputMode(m_handle.glfwWindow, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
        if (glfwRawMouseMotionSupported())
        {
            glfwSetInputMode(m_handle.glfwWindow, GLFW_RAW_MOUSE_MOTION, GLFW_TRUE);
        }
    }
    else
    {
        if (glfwRawMouseMotionSupported())
        {
            glfwSetInputMode(m_handle.glfwWindow, GLFW_RAW_MOUSE_MOTION, GLFW_FALSE);
        }
        glfwSetInputMode(m_handle.glfwWindow, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
    }

    m_mouseCaptureMode = mode;
}

[[nodiscard]] Window::MouseCaptureMode Window::GetMouseCaptureMode() const
{
    return m_mouseCaptureMode;
}

} // namespace Genesis::Platform
