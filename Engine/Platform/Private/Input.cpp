/// @file Input.cpp
/// @brief GLFW-based input system implementation.

#include <Genesis/Platform/Input.h>
#include <Genesis/Core/Assert.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <cstring>

namespace Genesis::Platform
{

namespace
{
    Input* s_activeInput = nullptr;

    [[nodiscard]] bool IsValidGlfwKeyCode(i32 key)
    {
        return
            (key >= GLFW_KEY_SPACE && key <= GLFW_KEY_GRAVE_ACCENT) ||
            (key >= GLFW_KEY_WORLD_1 && key <= GLFW_KEY_WORLD_2) ||
            (key >= GLFW_KEY_ESCAPE && key <= GLFW_KEY_END) ||
            (key >= GLFW_KEY_CAPS_LOCK && key <= GLFW_KEY_PAUSE) ||
            (key >= GLFW_KEY_F1 && key <= GLFW_KEY_F25) ||
            (key >= GLFW_KEY_KP_0 && key <= GLFW_KEY_KP_EQUAL) ||
            (key >= GLFW_KEY_LEFT_SHIFT && key <= GLFW_KEY_MENU);
    }
} // anonymous namespace

// ── Static Scroll Callback ──────────────────────────────────────────────────

void Input::ScrollCallback(GLFWwindow* window, double xOffset, double yOffset)
{
    (void)window;
    auto* self = s_activeInput;
    if (self)
    {
        self->m_scrollAccumX += xOffset;
        self->m_scrollAccumY += yOffset;
    }
}

// ── Input Implementation ────────────────────────────────────────────────────

Input::Input()
    : m_window(nullptr)
    , m_isInitialized(false)
    , m_mouseX(0.0)
    , m_mouseY(0.0)
    , m_mousePrevX(0.0)
    , m_mousePrevY(0.0)
    , m_scrollDeltaX(0.0)
    , m_scrollDeltaY(0.0)
    , m_scrollAccumX(0.0)
    , m_scrollAccumY(0.0)
{
    std::memset(m_keyCurrent, 0, sizeof(m_keyCurrent));
    std::memset(m_keyPrevious, 0, sizeof(m_keyPrevious));
    std::memset(m_mouseButtonCurrent, 0, sizeof(m_mouseButtonCurrent));
    std::memset(m_mouseButtonPrevious, 0, sizeof(m_mouseButtonPrevious));
}

void Input::Initialize(GLFWwindow* window)
{
    GEN_ASSERT(window != nullptr, "Input::Initialize — window must not be null");
    GEN_ASSERT(!m_isInitialized, "Input already initialized");
    GEN_ASSERT(s_activeInput == nullptr, "Only one active Input instance is supported");

    m_window = window;
    m_isInitialized = true;
    s_activeInput = this;

    // Register scroll callback
    // NOTE: Window keeps GLFW user pointer for Window callbacks.
    // Input uses the active input instance tracked in this module.
    glfwSetScrollCallback(m_window, ScrollCallback);

    // Initialize mouse position
    glfwGetCursorPos(m_window, &m_mouseX, &m_mouseY);
    m_mousePrevX = m_mouseX;
    m_mousePrevY = m_mouseY;
}

void Input::Shutdown()
{
    if (!m_isInitialized)
    {
        return;
    }

    if (m_window)
    {
        glfwSetScrollCallback(m_window, nullptr);
    }

    if (s_activeInput == this)
    {
        s_activeInput = nullptr;
    }

    m_window = nullptr;
    m_isInitialized = false;
}

void Input::Update()
{
    if (!m_isInitialized || !m_window)
    {
        return;
    }

    // Swap current → previous for edge detection
    std::memcpy(m_keyPrevious, m_keyCurrent, sizeof(m_keyCurrent));
    std::memcpy(m_mouseButtonPrevious, m_mouseButtonCurrent, sizeof(m_mouseButtonCurrent));

    // Poll keyboard state
    std::memset(m_keyCurrent, 0, sizeof(m_keyCurrent));

    for (i32 key = 0; key < static_cast<i32>(Key::MaxKeys); ++key)
    {
        if (!IsValidGlfwKeyCode(key))
        {
            continue;
        }

        // GLFW returns GLFW_PRESS, GLFW_RELEASE, or GLFW_REPEAT
        i32 state = glfwGetKey(m_window, key);
        m_keyCurrent[key] = (state == GLFW_PRESS || state == GLFW_REPEAT);
    }

    // Poll mouse button state
    for (i32 btn = 0; btn < static_cast<i32>(MouseButton::MaxButtons); ++btn)
    {
        m_mouseButtonCurrent[btn] = (glfwGetMouseButton(m_window, btn) == GLFW_PRESS);
    }

    // Update mouse position and compute delta
    m_mousePrevX = m_mouseX;
    m_mousePrevY = m_mouseY;
    glfwGetCursorPos(m_window, &m_mouseX, &m_mouseY);

    // Transfer accumulated scroll to delta, then reset accumulator
    m_scrollDeltaX = m_scrollAccumX;
    m_scrollDeltaY = m_scrollAccumY;
    m_scrollAccumX = 0.0;
    m_scrollAccumY = 0.0;
}

// ── Keyboard Queries ────────────────────────────────────────────────────────

[[nodiscard]] bool Input::IsKeyDown(Key key) const
{
    i32 k = static_cast<i32>(key);
    if (k < 0 || k >= static_cast<i32>(Key::MaxKeys))
    {
        return false;
    }
    return m_keyCurrent[k];
}

[[nodiscard]] bool Input::IsKeyUp(Key key) const
{
    return !IsKeyDown(key);
}

[[nodiscard]] bool Input::IsKeyPressed(Key key) const
{
    i32 k = static_cast<i32>(key);
    if (k < 0 || k >= static_cast<i32>(Key::MaxKeys))
    {
        return false;
    }
    return m_keyCurrent[k] && !m_keyPrevious[k];
}

[[nodiscard]] bool Input::IsKeyReleased(Key key) const
{
    i32 k = static_cast<i32>(key);
    if (k < 0 || k >= static_cast<i32>(Key::MaxKeys))
    {
        return false;
    }
    return !m_keyCurrent[k] && m_keyPrevious[k];
}

// ── Mouse Queries ───────────────────────────────────────────────────────────

[[nodiscard]] bool Input::IsMouseButtonDown(MouseButton button) const
{
    i32 b = static_cast<i32>(button);
    if (b < 0 || b >= static_cast<i32>(MouseButton::MaxButtons))
    {
        return false;
    }
    return m_mouseButtonCurrent[b];
}

[[nodiscard]] bool Input::IsMouseButtonUp(MouseButton button) const
{
    return !IsMouseButtonDown(button);
}

[[nodiscard]] bool Input::IsMouseButtonPressed(MouseButton button) const
{
    i32 b = static_cast<i32>(button);
    if (b < 0 || b >= static_cast<i32>(MouseButton::MaxButtons))
    {
        return false;
    }
    return m_mouseButtonCurrent[b] && !m_mouseButtonPrevious[b];
}

[[nodiscard]] bool Input::IsMouseButtonReleased(MouseButton button) const
{
    i32 b = static_cast<i32>(button);
    if (b < 0 || b >= static_cast<i32>(MouseButton::MaxButtons))
    {
        return false;
    }
    return !m_mouseButtonCurrent[b] && m_mouseButtonPrevious[b];
}

[[nodiscard]] f64 Input::MouseX() const
{
    return m_mouseX;
}

[[nodiscard]] f64 Input::MouseY() const
{
    return m_mouseY;
}

[[nodiscard]] f64 Input::MouseDeltaX() const
{
    return m_mouseX - m_mousePrevX;
}

[[nodiscard]] f64 Input::MouseDeltaY() const
{
    return m_mouseY - m_mousePrevY;
}

[[nodiscard]] f64 Input::ScrollDeltaX() const
{
    return m_scrollDeltaX;
}

[[nodiscard]] f64 Input::ScrollDeltaY() const
{
    return m_scrollDeltaY;
}

} // namespace Genesis::Platform
