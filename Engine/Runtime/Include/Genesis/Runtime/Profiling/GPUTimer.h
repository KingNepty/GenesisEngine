#pragma once

/// @file GPUTimer.h
/// @brief Vulkan GPU timestamp event helpers for frame profiling.

#include "ProfilerManager.h"

namespace Genesis::Runtime
{

inline void BeginGPUEvent(VkCommandBuffer cmdBuffer, const char* name)
{
    ProfilerManager::Get().BeginGPUEvent(cmdBuffer, name);
}

inline void EndGPUEvent(VkCommandBuffer cmdBuffer)
{
    ProfilerManager::Get().EndGPUEvent(cmdBuffer);
}

class GPUScopedTimer
{
public:
    GPUScopedTimer(VkCommandBuffer cmdBuffer, const char* label)
        : m_cmd(cmdBuffer)
    {
        BeginGPUEvent(m_cmd, label);
    }

    ~GPUScopedTimer()
    {
        EndGPUEvent(m_cmd);
    }

private:
    VkCommandBuffer m_cmd = VK_NULL_HANDLE;
};

} // namespace Genesis::Runtime

#define GENESIS_GPU_TIMER_CONCAT_INNER(a, b) a##b
#define GENESIS_GPU_TIMER_CONCAT(a, b) GENESIS_GPU_TIMER_CONCAT_INNER(a, b)
#define GPU_SCOPED_TIMER(cmd, name) \
    ::Genesis::Runtime::GPUScopedTimer GENESIS_GPU_TIMER_CONCAT(_genGpuTimer_, __COUNTER__)(cmd, name)
