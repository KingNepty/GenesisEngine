#pragma once

/// @file NameComponent.h
/// @brief Optional editor-friendly entity name component.

#include <Genesis/Core/Types.h>

namespace Genesis::Scene
{

struct NameComponent
{
    static constexpr usize kMaxNameLength = 63;
    char name[kMaxNameLength + 1] = {};
};

} // namespace Genesis::Scene
