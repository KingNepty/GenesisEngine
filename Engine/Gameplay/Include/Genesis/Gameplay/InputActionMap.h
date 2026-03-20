#pragma once

/// @file InputActionMap.h
/// @brief Runtime-facing input action map definitions and bindings.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/String/StringId.h>
#include <Genesis/Platform/Input.h>

#include <vector>

namespace Genesis::Gameplay
{

enum class InputActionValueType : u8
{
    Button,
    Axis1D,
};

enum class InputBindingType : u8
{
    Button,
    AxisPositive,
    AxisNegative,
};

struct InputActionDefinition
{
    StringId action{};
    InputActionValueType valueType = InputActionValueType::Button;
    f32 deadZone = 0.1f;
};

struct InputActionBinding
{
    StringId action{};
    StringId context{}; // Empty = always active.
    Platform::Key key = Platform::Key::Unknown;
    bool physicalKey = true;
    InputBindingType type = InputBindingType::Button;
    f32 scale = 1.0f;
};

struct InputActionMap
{
    std::vector<InputActionDefinition> actions{};
    std::vector<InputActionBinding> bindings{};
    StringId defaultContext = "Game"_sid;
};

} // namespace Genesis::Gameplay
