#pragma once

#include <Genesis/Core/Types.h>

#include <vector>

namespace Genesis::Scene
{

[[nodiscard]] u32 SelectLODByDistance(
    const std::vector<float>& lodDistances,
    float distance,
    u32 currentLOD,
    float hysteresis);

} // namespace Genesis::Scene
