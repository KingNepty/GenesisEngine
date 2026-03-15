#pragma once

/// @file ProfilerManager.h
/// @brief Central CPU/GPU profiler data collection for Runtime and Editor.

#include <Genesis/Core/Types.h>

#include <vulkan/vulkan.h>

#include <array>
#include <chrono>
#include <string>
#include <vector>

namespace Genesis::Runtime
{

struct ProfileSample
{
    std::string name;
    f32         durationMs = 0.0f;
};

struct RenderFrameStatsSnapshot
{
    f32 renderFps = 0.0f;
    f32 renderAvgFps = 0.0f;
    f32 renderSkipPercent = 0.0f;
    f32 presentAvgMs = 0.0f;
    f32 presentP95Ms = 0.0f;
    f32 presentP99Ms = 0.0f;
    f32 presentJitterMs = 0.0f;
};

struct RayTracingStatsSnapshot
{
    u32 tlasInstances = 0;
    u32 blasCount = 0;
    f32 avgTrianglesPerBlas = 0.0f;
    u32 maxTrianglesPerBlas = 0;
    u32 rayQueriesPerFrame = 0;
    u32 shadowRaysPerFrame = 0;
};

struct FrameProfileData
{
    u64                       frameNumber = 0;
    f32                       frameTimeMs = 0.0f;
    RenderFrameStatsSnapshot  render{};
    RayTracingStatsSnapshot   rayTracing{};
    std::vector<ProfileSample> cpuSamples;
    std::vector<ProfileSample> gpuSamples;
};

class ProfilerManager
{
public:
    static ProfilerManager& Get()
    {
        static ProfilerManager instance;
        return instance;
    }

    void BeginFrame(u32 frameIndex)
    {
        m_currentRecordIndex = static_cast<u32>(m_frameCounter % m_records.size());
        FrameProfileData& current = m_records[m_currentRecordIndex];
        current.frameNumber = m_frameCounter;
        current.frameTimeMs = 0.0f;
        current.render = {};
        current.rayTracing = {};
        current.cpuSamples.clear();
        current.gpuSamples.clear();

        if (m_gpuInitialized && m_frameCounter > 0 && m_gpuFramesInFlight > 0)
        {
            const u32 resolvedFrameSlot =
                (frameIndex + m_gpuFramesInFlight - 1u) % m_gpuFramesInFlight;

            const u32 previousRecordIndex =
                static_cast<u32>((m_frameCounter - 1u) % m_records.size());

            if (ResolveGPUFrame(resolvedFrameSlot, m_records[previousRecordIndex].gpuSamples))
            {
                m_latestReadyRecordIndex = previousRecordIndex;
                m_hasLatestFrame = true;
            }
        }
        else if (m_frameCounter > 0)
        {
            m_latestReadyRecordIndex =
                static_cast<u32>((m_frameCounter - 1u) % m_records.size());
            m_hasLatestFrame = true;
        }

        m_cpuFrameStart = Clock::now();
    }

    void EndFrame()
    {
        const auto end = Clock::now();
        const f64 frameMs = std::chrono::duration<f64, std::milli>(end - m_cpuFrameStart).count();

        FrameProfileData& current = m_records[m_currentRecordIndex];
        current.frameTimeMs = static_cast<f32>(frameMs);

        if (!m_gpuInitialized)
        {
            m_latestReadyRecordIndex = m_currentRecordIndex;
            m_hasLatestFrame = true;
        }

        ++m_frameCounter;
    }

    void AddCPUSample(const char* name, f64 durationMs)
    {
        if (name == nullptr || name[0] == '\0')
        {
            return;
        }

        ProfileSample sample{};
        sample.name = name;
        sample.durationMs = static_cast<f32>(durationMs);
        m_records[m_currentRecordIndex].cpuSamples.emplace_back(std::move(sample));
    }

    void SetRenderFrameStats(const RenderFrameStatsSnapshot& stats)
    {
        m_records[m_currentRecordIndex].render = stats;
    }

    void SetRayTracingStats(const RayTracingStatsSnapshot& stats)
    {
        m_records[m_currentRecordIndex].rayTracing = stats;
    }

    [[nodiscard]] bool InitializeGPU(
        VkDevice device,
        u32 framesInFlight,
        f32 timestampPeriodNs,
        u32 maxGpuEventsPerFrame = 64)
    {
        ShutdownGPU();

        if (device == VK_NULL_HANDLE || framesInFlight == 0 || timestampPeriodNs <= 0.0f)
        {
            return false;
        }

        m_gpuDevice = device;
        m_gpuFramesInFlight = framesInFlight;
        m_timestampPeriodNs = timestampPeriodNs;
        m_maxQueries = maxGpuEventsPerFrame * 2u;

        m_queryPools.assign(framesInFlight, VK_NULL_HANDLE);
        m_gpuFrameStates.assign(framesInFlight, GPUFrameState{});

        VkQueryPoolCreateInfo queryInfo{};
        queryInfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
        queryInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
        queryInfo.queryCount = m_maxQueries;

        for (u32 i = 0; i < framesInFlight; ++i)
        {
            if (vkCreateQueryPool(m_gpuDevice, &queryInfo, nullptr, &m_queryPools[i]) != VK_SUCCESS)
            {
                ShutdownGPU();
                return false;
            }
        }

        m_gpuInitialized = true;
        return true;
    }

    void ShutdownGPU()
    {
        if (m_gpuDevice != VK_NULL_HANDLE)
        {
            for (VkQueryPool pool : m_queryPools)
            {
                if (pool != VK_NULL_HANDLE)
                {
                    vkDestroyQueryPool(m_gpuDevice, pool, nullptr);
                }
            }
        }

        m_queryPools.clear();
        m_gpuFrameStates.clear();
        m_gpuDevice = VK_NULL_HANDLE;
        m_gpuFramesInFlight = 0;
        m_maxQueries = 0;
        m_timestampPeriodNs = 0.0f;
        m_gpuInitialized = false;
    }

    void BeginGPUFrame(VkCommandBuffer cmd, u32 frameIndex)
    {
        if (!m_gpuInitialized || cmd == VK_NULL_HANDLE || m_gpuFramesInFlight == 0)
        {
            return;
        }

        const u32 frameSlot = frameIndex % m_gpuFramesInFlight;
        m_currentGpuFrameSlot = frameSlot;
        VkQueryPool pool = m_queryPools[frameSlot];
        if (pool == VK_NULL_HANDLE)
        {
            return;
        }

        vkCmdResetQueryPool(cmd, pool, 0, m_maxQueries);

        GPUFrameState& state = m_gpuFrameStates[frameSlot];
        state.events.clear();
        state.openEventStack.clear();
        state.nextQuery = 0;
        state.valid = true;
    }

    void BeginGPUEvent(VkCommandBuffer cmd, const char* name)
    {
        if (!m_gpuInitialized || cmd == VK_NULL_HANDLE ||
            m_gpuFramesInFlight == 0 || name == nullptr || name[0] == '\0')
        {
            return;
        }

        const u32 frameSlot = m_currentGpuFrameSlot % m_gpuFramesInFlight;
        GPUFrameState& state = m_gpuFrameStates[frameSlot];
        VkQueryPool pool = m_queryPools[frameSlot];

        if (!state.valid || pool == VK_NULL_HANDLE || state.nextQuery + 1u >= m_maxQueries)
        {
            return;
        }

        const u32 startQuery = state.nextQuery++;
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, startQuery);

        GPUEventState event{};
        event.name = name;
        event.startQuery = startQuery;
        event.endQuery = kInvalidIndex;

        state.events.emplace_back(std::move(event));
        state.openEventStack.emplace_back(static_cast<u32>(state.events.size() - 1u));
    }

    void EndGPUEvent(VkCommandBuffer cmd)
    {
        if (!m_gpuInitialized || cmd == VK_NULL_HANDLE || m_gpuFramesInFlight == 0)
        {
            return;
        }

        const u32 frameSlot = m_currentGpuFrameSlot % m_gpuFramesInFlight;
        GPUFrameState& state = m_gpuFrameStates[frameSlot];
        VkQueryPool pool = m_queryPools[frameSlot];

        if (!state.valid || pool == VK_NULL_HANDLE || state.openEventStack.empty() ||
            state.nextQuery >= m_maxQueries)
        {
            return;
        }

        const u32 eventIndex = state.openEventStack.back();
        state.openEventStack.pop_back();

        const u32 endQuery = state.nextQuery++;
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, endQuery);
        state.events[eventIndex].endQuery = endQuery;
    }

    [[nodiscard]] const FrameProfileData& GetLatestFrameData() const
    {
        return m_records[m_latestReadyRecordIndex];
    }

    [[nodiscard]] bool HasFrameData() const { return m_hasLatestFrame; }

private:
    using Clock = std::chrono::steady_clock;

    struct GPUEventState
    {
        std::string name;
        u32         startQuery = kInvalidIndex;
        u32         endQuery   = kInvalidIndex;
    };

    struct GPUFrameState
    {
        std::vector<GPUEventState> events;
        std::vector<u32>           openEventStack;
        u32                        nextQuery = 0;
        bool                       valid = false;
    };

    ProfilerManager() = default;

    [[nodiscard]] bool ResolveGPUFrame(u32 frameSlot, std::vector<ProfileSample>& outSamples)
    {
        outSamples.clear();

        if (!m_gpuInitialized || frameSlot >= m_queryPools.size())
        {
            return false;
        }

        const VkQueryPool pool = m_queryPools[frameSlot];
        const GPUFrameState& state = m_gpuFrameStates[frameSlot];
        if (pool == VK_NULL_HANDLE || !state.valid || state.nextQuery == 0 || state.events.empty())
        {
            return false;
        }

        std::vector<u64> queryData(static_cast<usize>(state.nextQuery) * 2u, 0ull);
        const VkResult result = vkGetQueryPoolResults(
            m_gpuDevice,
            pool,
            0,
            state.nextQuery,
            static_cast<VkDeviceSize>(queryData.size() * sizeof(u64)),
            queryData.data(),
            static_cast<VkDeviceSize>(sizeof(u64) * 2u),
            VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);

        if (result == VK_NOT_READY)
        {
            return false;
        }

        if (result != VK_SUCCESS)
        {
            return false;
        }

        for (const GPUEventState& event : state.events)
        {
            if (event.startQuery == kInvalidIndex || event.endQuery == kInvalidIndex ||
                event.startQuery >= state.nextQuery || event.endQuery >= state.nextQuery)
            {
                continue;
            }

            const usize startBase = static_cast<usize>(event.startQuery) * 2u;
            const usize endBase = static_cast<usize>(event.endQuery) * 2u;

            const u64 startAvailable = queryData[startBase + 1u];
            const u64 endAvailable = queryData[endBase + 1u];
            if (startAvailable == 0ull || endAvailable == 0ull)
            {
                continue;
            }

            const u64 startTs = queryData[startBase];
            const u64 endTs = queryData[endBase];
            if (endTs < startTs)
            {
                continue;
            }

            const u64 delta = endTs - startTs;
            const f64 durationMs = static_cast<f64>(delta) * static_cast<f64>(m_timestampPeriodNs) * 1e-6;

            ProfileSample sample{};
            sample.name = event.name;
            sample.durationMs = static_cast<f32>(durationMs);
            outSamples.emplace_back(std::move(sample));
        }

        return true;
    }

    std::array<FrameProfileData, 2> m_records{};
    u64                             m_frameCounter = 0;
    u32                             m_currentRecordIndex = 0;
    u32                             m_latestReadyRecordIndex = 0;
    bool                            m_hasLatestFrame = false;

    Clock::time_point m_cpuFrameStart = Clock::now();

    VkDevice                 m_gpuDevice = VK_NULL_HANDLE;
    std::vector<VkQueryPool> m_queryPools;
    std::vector<GPUFrameState> m_gpuFrameStates;
    u32                      m_gpuFramesInFlight = 0;
    u32                      m_maxQueries = 0;
    f32                      m_timestampPeriodNs = 0.0f;
    bool                     m_gpuInitialized = false;
    u32                      m_currentGpuFrameSlot = 0;
};

} // namespace Genesis::Runtime
