#pragma once

/// @file GameplayEventQueue.h
/// @brief Per-world double-buffered event queues for frame/fixed/deferred channels.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Containers/Span.h>
#include <Genesis/Core/String/StringId.h>
#include <Genesis/Core/Math/Vec4.h>
#include <Genesis/ECS/Entity.h>

#include <vector>

namespace Genesis::Gameplay
{

struct GameplayEvent
{
    StringId type{};
    ECS::Entity source = ECS::Entity::Invalid();
    ECS::Entity target = ECS::Entity::Invalid();
    Vec4 payload = Vec4::Zero();
};

class EventQueue
{
public:
    void PublishFrame(const GameplayEvent& evt);
    void PublishFixed(const GameplayEvent& evt);
    void PublishDeferred(const GameplayEvent& evt);

    void BeginFrame();
    void BeginFixedTick();

    [[nodiscard]] Span<const GameplayEvent> FrameEvents() const;
    [[nodiscard]] Span<const GameplayEvent> FixedEvents() const;
    [[nodiscard]] Span<const GameplayEvent> DeferredEvents() const;

private:
    std::vector<GameplayEvent> m_frameRead{};
    std::vector<GameplayEvent> m_frameWrite{};

    std::vector<GameplayEvent> m_fixedRead{};
    std::vector<GameplayEvent> m_fixedWrite{};

    std::vector<GameplayEvent> m_deferredRead{};
    std::vector<GameplayEvent> m_deferredWrite{};
};

} // namespace Genesis::Gameplay
