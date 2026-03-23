#include <Genesis/Gameplay/InputActionRuntime.h>

#include <Genesis/Platform/Input.h>

#include <algorithm>
#include <cmath>

namespace Genesis::Gameplay
{

namespace
{
[[nodiscard]] static bool IsBindingContextActive(const InputActionBinding& binding, StringId activeContext)
{
    // If no active context is set, keep bindings active instead of dropping
    // all input for context-scoped action maps.
    return !binding.context.IsValid() || !activeContext.IsValid() || binding.context == activeContext;
}

[[nodiscard]] static f32 Clamp01Signed(f32 value)
{
    return std::clamp(value, -1.0f, 1.0f);
}

[[nodiscard]] static bool IsKeyDownForBinding(const Platform::Input& input, const InputActionBinding& binding)
{
    // Accept either physical or logical path so a backend/layout regression
    // in one path does not make actions unresponsive.
    return binding.physicalKey
        ? (input.IsPhysicalKeyDown(binding.key) || input.IsKeyDown(binding.key))
        : (input.IsKeyDown(binding.key) || input.IsPhysicalKeyDown(binding.key));
}

[[nodiscard]] static bool IsKeyPressedForBinding(const Platform::Input& input, const InputActionBinding& binding)
{
    return binding.physicalKey
        ? (input.IsPhysicalKeyPressed(binding.key) || input.IsKeyPressed(binding.key))
        : (input.IsKeyPressed(binding.key) || input.IsPhysicalKeyPressed(binding.key));
}

[[nodiscard]] static bool IsKeyReleasedForBinding(const Platform::Input& input, const InputActionBinding& binding)
{
    return binding.physicalKey
        ? (input.IsPhysicalKeyReleased(binding.key) || input.IsKeyReleased(binding.key))
        : (input.IsKeyReleased(binding.key) || input.IsPhysicalKeyReleased(binding.key));
}
} // namespace

void InputActionRuntime::SetActionMap(const InputActionMap* actionMap)
{
    m_map = actionMap;
    m_activeContext = (m_map != nullptr) ? m_map->defaultContext : StringId{};
    RebuildActionCache();
}

void InputActionRuntime::SetActiveContext(StringId context)
{
    m_activeContext = context;
}

void InputActionRuntime::Update(const Platform::Input& input)
{
    if (m_map == nullptr)
    {
        return;
    }

    for (InputActionState& state : m_states)
    {
        state.value = 0.0f;
        state.flags = static_cast<InputActionFlags>(static_cast<u8>(state.flags)
            & (static_cast<u8>(InputActionFlags::Pressed) | static_cast<u8>(InputActionFlags::Released)));
    }

    for (const InputActionBinding& binding : m_map->bindings)
    {
        if (!IsBindingContextActive(binding, m_activeContext))
        {
            continue;
        }

        const auto it = m_actionToState.find(binding.action.GetHash());
        if (it == m_actionToState.end())
        {
            continue;
        }

        InputActionState& state = m_states[it->second];
        const bool down = IsKeyDownForBinding(input, binding);
        const bool pressed = IsKeyPressedForBinding(input, binding);
        const bool released = IsKeyReleasedForBinding(input, binding);

        if (pressed)
        {
            state.flags = state.flags | InputActionFlags::Pressed;
        }
        if (down)
        {
            state.flags = state.flags | InputActionFlags::Held;
        }
        if (released)
        {
            state.flags = state.flags | InputActionFlags::Released;
        }

        const f32 scale = binding.scale;
        switch (binding.type)
        {
            case InputBindingType::Button:
            {
                if (down)
                {
                    state.value = (std::fabs(scale) > std::fabs(state.value)) ? scale : state.value;
                }
                break;
            }
            case InputBindingType::AxisPositive:
            {
                if (down)
                {
                    state.value += std::fabs(scale);
                }
                break;
            }
            case InputBindingType::AxisNegative:
            {
                if (down)
                {
                    state.value -= std::fabs(scale);
                }
                break;
            }
            default:
                break;
        }
    }

    for (usize i = 0; i < m_states.size(); ++i)
    {
        InputActionState& state = m_states[i];
        state.value = Clamp01Signed(state.value);

        const f32 deadZone = std::max(0.0f, m_definitions[i].deadZone);
        if (std::fabs(state.value) < deadZone)
        {
            state.value = 0.0f;
        }
    }
}

void InputActionRuntime::ConsumeTransientFlags()
{
    for (InputActionState& state : m_states)
    {
        state.flags = static_cast<InputActionFlags>(static_cast<u8>(state.flags)
            & static_cast<u8>(InputActionFlags::Held));
    }
}

const InputActionState* InputActionRuntime::FindAction(StringId action) const
{
    const auto it = m_actionToState.find(action.GetHash());
    if (it == m_actionToState.end())
    {
        return nullptr;
    }
    return &m_states[it->second];
}

void InputActionRuntime::RebuildActionCache()
{
    m_actionToState.clear();
    m_states.clear();
    m_definitions.clear();

    if (m_map == nullptr)
    {
        return;
    }

    auto ensureAction = [this](const InputActionDefinition& definition)
    {
        const u64 key = definition.action.GetHash();
        if (key == 0 || m_actionToState.find(key) != m_actionToState.end())
        {
            return;
        }

        const usize index = m_states.size();
        m_actionToState.emplace(key, index);
        m_states.push_back(InputActionState{});
        m_definitions.push_back(definition);
    };

    for (const InputActionDefinition& definition : m_map->actions)
    {
        ensureAction(definition);
    }

    for (const InputActionBinding& binding : m_map->bindings)
    {
        InputActionDefinition fallback{};
        fallback.action = binding.action;
        fallback.valueType = InputActionValueType::Axis1D;
        fallback.deadZone = 0.1f;
        ensureAction(fallback);
    }
}

} // namespace Genesis::Gameplay
