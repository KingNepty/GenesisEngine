#include <Genesis/Scene/LodSelection.h>

#include <algorithm>

namespace Genesis::Scene
{

u32 SelectLODByDistance(const std::vector<float>& lodDistances,
                        float distance,
                        u32 currentLOD,
                        float hysteresis)
{
    if (lodDistances.empty())
    {
        return 0u;
    }

    const u32 maxLod = static_cast<u32>(lodDistances.size() - 1u);
    u32 resolvedLod = std::min(currentLOD, maxLod);
    const float safeHysteresis = std::max(hysteresis, 0.0f);

    while (resolvedLod < maxLod)
    {
        const float threshold = lodDistances[resolvedLod + 1u] + safeHysteresis;
        if (distance < threshold)
        {
            break;
        }
        ++resolvedLod;
    }

    while (resolvedLod > 0u)
    {
        const float threshold = lodDistances[resolvedLod] - safeHysteresis;
        if (distance >= threshold)
        {
            break;
        }
        --resolvedLod;
    }

    return std::min(resolvedLod, maxLod);
}

} // namespace Genesis::Scene
