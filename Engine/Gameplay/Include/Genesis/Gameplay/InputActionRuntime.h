#pragma once

/// @file InputActionRuntime.h
/// @brief Evaluates action map bindings into per-action pressed/held/released + axis values.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/String/StringId.h>
#include <Genesis/Gameplay/InputActionMap.h>

#include <unordered_map>
#include <vector>

namespace Genesis::Platform
{
class Input;
}

namespace Genesis::Gameplay
{

enum class InputActionFlags : u8
{
    None = 0,
    Pressed = 1u << 0u,
    Held = 1u << 1u,
    Released = 1u << 2u,
};

[[nodiscard]] inline InputActionFlags operator|(InputActionFlags a, InputActionFlags b)
{
    return static_cast<InputActionFlags>(static_cast<u8>(a) | static_cast<u8>(b));
}

struct InputActionState
{
    f32 value = 0.0f;
    InputActionFlags flags = InputActionFlags::None;

    [[nodiscard]] bool IsPressed() const
    {
        return (static_cast<u8>(flags) & static_cast<u8>(InputActionFlags::Pressed)) != 0u;
    }
    [[nodiscard]] bool IsHeld() const
    {
        return (static_cast<u8>(flags) & static_cast<u8>(InputActionFlags::Held)) != 0u;
    }
    [[nodiscard]] bool IsReleased() const
    {
        return (static_cast<u8>(flags) & static_cast<u8>(InputActionFlags::Released)) != 0u;
    }
};

class InputActionRuntime
{
public:
    void SetActionMap(const InputActionMap* actionMap);
    void SetActiveContext(StringId context);

    [[nodiscard]] StringId GetActiveContext() const { return m_activeContext; }

    void Update(const Platform::Input& input);
    void ConsumeTransientFlags();

    [[nodiscard]] const InputActionState* FindAction(StringId action) const;

private:
    void RebuildActionCache();

    const InputActionMap* m_map = nullptr;
    StringId m_activeContext{};
    std::unordered_map<u64, usize> m_actionToState{};
    std::vector<InputActionState> m_states{};
    std::vector<InputActionDefinition> m_definitions{};
};

} // namespace Genesis::Gameplay
