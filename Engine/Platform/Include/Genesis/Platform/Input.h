#pragma once

/// @file Input.h
/// @brief Platform-independent input system for keyboard, mouse, and gamepad.
/// @details Provides polled state queries and an event queue. Input reads events
///          from GLFW but does NOT own the window — the Window module is separate.
///          Call Update() once per frame to refresh input state.

#include <Genesis/Core/Types.h>

// Forward-declare to avoid GLFW in public header
struct GLFWwindow;

namespace Genesis::Platform
{

// ── Key Codes ───────────────────────────────────────────────────────────────

/// @brief Keyboard key codes (matches GLFW key codes for direct mapping).
enum class Key : i32
{
    Unknown      = -1,
    Space        = 32,
    Apostrophe   = 39,
    Comma        = 44,
    Minus        = 45,
    Period       = 46,
    Slash        = 47,
    Num0 = 48, Num1 = 49, Num2 = 50, Num3 = 51, Num4 = 52,
    Num5 = 53, Num6 = 54, Num7 = 55, Num8 = 56, Num9 = 57,
    Semicolon    = 59,
    Equal        = 61,
    A = 65, B = 66, C = 67, D = 68, E = 69, F = 70, G = 71,
    H = 72, I = 73, J = 74, K = 75, L = 76, M = 77, N = 78,
    O = 79, P = 80, Q = 81, R = 82, S = 83, T = 84, U = 85,
    V = 86, W = 87, X = 88, Y = 89, Z = 90,
    LeftBracket  = 91,
    Backslash    = 92,
    RightBracket = 93,
    GraveAccent  = 96,
    Escape       = 256,
    Enter        = 257,
    Tab          = 258,
    Backspace    = 259,
    Insert       = 260,
    Delete       = 261,
    Right        = 262,
    Left         = 263,
    Down         = 264,
    Up           = 265,
    PageUp       = 266,
    PageDown     = 267,
    Home         = 268,
    End          = 269,
    CapsLock     = 280,
    ScrollLock   = 281,
    NumLock      = 282,
    PrintScreen  = 283,
    Pause        = 284,
    F1  = 290, F2  = 291, F3  = 292, F4  = 293, F5  = 294, F6  = 295,
    F7  = 296, F8  = 297, F9  = 298, F10 = 299, F11 = 300, F12 = 301,
    LeftShift    = 340,
    LeftControl  = 341,
    LeftAlt      = 342,
    LeftSuper    = 343,
    RightShift   = 344,
    RightControl = 345,
    RightAlt     = 346,
    RightSuper   = 347,
    Menu         = 348,

    MaxKeys      = 512  ///< Maximum number of key codes tracked.
};

// ── Mouse Button Codes ──────────────────────────────────────────────────────

/// @brief Mouse button codes.
enum class MouseButton : i32
{
    Left   = 0,
    Right  = 1,
    Middle = 2,
    Button4 = 3,
    Button5 = 4,

    MaxButtons = 8  ///< Maximum number of mouse buttons tracked.
};

// ── Input System ────────────────────────────────────────────────────────────

/// @brief Input state manager — polls keyboard and mouse from a GLFW window.
///
/// Maintains current and previous frame state to detect press/release edges.
/// Does NOT own the window. Must be updated each frame via Update().
///
/// @note Not thread-safe. Should only be called from the main thread.
class Input
{
public:
    /// @brief Constructs an uninitialized input system.
    Input();

    // Non-copyable
    Input(const Input&) = delete;
    Input& operator=(const Input&) = delete;

    ~Input() = default;

    /// @brief Initializes input to read from the given GLFW window.
    /// @param window GLFW window to read input from (not owned).
    void Initialize(GLFWwindow* window);

    /// @brief Shuts down the input system.
    void Shutdown();

    /// @brief Updates input state. Call once per frame AFTER PollEvents().
    void Update();

    // ── Keyboard ────────────────────────────────────────────────────────────

    /// @brief Returns true if the key is currently held down.
    [[nodiscard]] bool IsKeyDown(Key key) const;

    /// @brief Returns true if the key is currently up (not pressed).
    [[nodiscard]] bool IsKeyUp(Key key) const;

    /// @brief Returns true on the frame the key was first pressed.
    [[nodiscard]] bool IsKeyPressed(Key key) const;

    /// @brief Returns true on the frame the key was released.
    [[nodiscard]] bool IsKeyReleased(Key key) const;

    /// @brief Returns true if the physical key position (US key token) is currently held down.
    /// @details Uses GLFW scancodes so bindings are layout-independent (AZERTY/QWERTY).
    [[nodiscard]] bool IsPhysicalKeyDown(Key key) const;

    /// @brief Returns true if the physical key position (US key token) is currently up.
    [[nodiscard]] bool IsPhysicalKeyUp(Key key) const;

    /// @brief Returns true on the frame the physical key position was first pressed.
    [[nodiscard]] bool IsPhysicalKeyPressed(Key key) const;

    /// @brief Returns true on the frame the physical key position was released.
    [[nodiscard]] bool IsPhysicalKeyReleased(Key key) const;

    /// @brief Returns true when a key producing the given letter was pressed this frame.
    /// @details Uses current keyboard layout via GLFW key names (for example AZERTY/QWERTY).
    ///          Expected input is ASCII letter ('a'..'z' or 'A'..'Z').
    [[nodiscard]] bool IsLayoutLetterPressed(char letter) const;

    // ── Mouse ───────────────────────────────────────────────────────────────

    /// @brief Returns true if the mouse button is currently held down.
    [[nodiscard]] bool IsMouseButtonDown(MouseButton button) const;

    /// @brief Returns true if the mouse button is currently up.
    [[nodiscard]] bool IsMouseButtonUp(MouseButton button) const;

    /// @brief Returns true on the frame the mouse button was first pressed.
    [[nodiscard]] bool IsMouseButtonPressed(MouseButton button) const;

    /// @brief Returns true on the frame the mouse button was released.
    [[nodiscard]] bool IsMouseButtonReleased(MouseButton button) const;

    /// @brief Returns the current mouse X position in window coordinates.
    [[nodiscard]] f64 MouseX() const;

    /// @brief Returns the current mouse Y position in window coordinates.
    [[nodiscard]] f64 MouseY() const;

    /// @brief Returns the mouse X movement since last frame.
    [[nodiscard]] f64 MouseDeltaX() const;

    /// @brief Returns the mouse Y movement since last frame.
    [[nodiscard]] f64 MouseDeltaY() const;

    /// @brief Returns the scroll wheel offset since last frame.
    [[nodiscard]] f64 ScrollDeltaX() const;

    /// @brief Returns the scroll wheel offset since last frame.
    [[nodiscard]] f64 ScrollDeltaY() const;

    /// @brief Resets mouse delta baseline to current cursor position.
    /// @details Use after cursor-mode transitions to avoid one-frame jump deltas.
    void ResetMouseDelta();

private:
    static constexpr usize kMaxScancodes = 512;

    GLFWwindow* m_window = nullptr;
    bool        m_isInitialized = false;

    // Keyboard state: current and previous frame
    bool m_keyCurrent[static_cast<usize>(Key::MaxKeys)]  = {};
    bool m_keyPrevious[static_cast<usize>(Key::MaxKeys)] = {};

    // Mouse button state: current and previous frame
    bool m_mouseButtonCurrent[static_cast<usize>(MouseButton::MaxButtons)]  = {};
    bool m_mouseButtonPrevious[static_cast<usize>(MouseButton::MaxButtons)] = {};

    // Mouse position
    f64 m_mouseX         = 0.0;
    f64 m_mouseY         = 0.0;
    f64 m_mousePrevX     = 0.0;
    f64 m_mousePrevY     = 0.0;

    // Scroll
    f64 m_scrollDeltaX   = 0.0;
    f64 m_scrollDeltaY   = 0.0;

    // GLFW scroll callback (accumulated between frames)
    static void ScrollCallback(GLFWwindow* window, double xOffset, double yOffset);

    // GLFW key callback (tracks scancode state for physical/layout-independent input)
    static void KeyCallback(GLFWwindow* window, int key, int scancode, int action, int mods);

    // Accumulated scroll (reset each frame in Update())
    f64 m_scrollAccumX = 0.0;
    f64 m_scrollAccumY = 0.0;

    // Physical key state (scancode): current, previous, and live event-fed state.
    bool m_scancodeCurrent[kMaxScancodes]  = {};
    bool m_scancodePrevious[kMaxScancodes] = {};
    bool m_scancodeLive[kMaxScancodes]     = {};
};

} // namespace Genesis::Platform
