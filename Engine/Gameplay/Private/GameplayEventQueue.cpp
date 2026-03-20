#include <Genesis/Gameplay/GameplayEventQueue.h>

#include <utility>

namespace Genesis::Gameplay
{

void EventQueue::PublishFrame(const GameplayEvent& evt)
{
    m_frameWrite.push_back(evt);
}

void EventQueue::PublishFixed(const GameplayEvent& evt)
{
    m_fixedWrite.push_back(evt);
}

void EventQueue::PublishDeferred(const GameplayEvent& evt)
{
    m_deferredWrite.push_back(evt);
}

void EventQueue::BeginFrame()
{
    std::swap(m_frameRead, m_frameWrite);
    m_frameWrite.clear();

    std::swap(m_deferredRead, m_deferredWrite);
    m_deferredWrite.clear();
}

void EventQueue::BeginFixedTick()
{
    std::swap(m_fixedRead, m_fixedWrite);
    m_fixedWrite.clear();
}

Span<const GameplayEvent> EventQueue::FrameEvents() const
{
    return Span<const GameplayEvent>(m_frameRead.data(), m_frameRead.size());
}

Span<const GameplayEvent> EventQueue::FixedEvents() const
{
    return Span<const GameplayEvent>(m_fixedRead.data(), m_fixedRead.size());
}

Span<const GameplayEvent> EventQueue::DeferredEvents() const
{
    return Span<const GameplayEvent>(m_deferredRead.data(), m_deferredRead.size());
}

} // namespace Genesis::Gameplay
