/// @file ProfilerPanel.cpp
/// @brief Runtime CPU/GPU profiling panel implementation.

#include <Genesis/Editor/Panels/ProfilerPanel.h>

#include <Genesis/Runtime/EngineContext.h>
#include <Genesis/Runtime/Profiling/ProfilerManager.h>

#include <imgui.h>

namespace Genesis::Editor
{

namespace
{

[[nodiscard]] bool TryFindSampleMs(
    const std::vector<Runtime::ProfileSample>& samples,
    const char* name,
    f32& outMs)
{
    for (const Runtime::ProfileSample& sample : samples)
    {
        if (sample.name == name)
        {
            outMs = sample.durationMs;
            return true;
        }
    }

    return false;
}

void DrawMetric(const char* label, const std::vector<Runtime::ProfileSample>& samples, const char* sampleName)
{
    f32 sampleMs = 0.0f;
    if (TryFindSampleMs(samples, sampleName, sampleMs))
    {
        ImGui::Text("%s: %.3f ms", label, sampleMs);
        return;
    }

    ImGui::TextDisabled("%s: n/a", label);
}

} // namespace

void ProfilerPanel::Draw(const Runtime::EngineContext& /*ctx*/, bool* pOpen)
{
    if (!ImGui::Begin("Profiler", pOpen))
    {
        ImGui::End();
        return;
    }

    Runtime::ProfilerManager& profiler = Runtime::ProfilerManager::Get();
    if (!profiler.HasFrameData())
    {
        ImGui::TextDisabled("No profiler data yet");
        ImGui::End();
        return;
    }

    const Runtime::FrameProfileData& frame = profiler.GetLatestFrameData();

    if (ImGui::CollapsingHeader("Frame", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::Text("Frame time: %.2f ms", frame.frameTimeMs);

        m_frameHistory[m_frameHistoryCursor] = frame.frameTimeMs;
        m_frameHistoryCursor = (m_frameHistoryCursor + 1u) % m_frameHistory.size();
        ImGui::PlotLines("Frame (ms)", m_frameHistory.data(), static_cast<int>(m_frameHistory.size()),
                         static_cast<int>(m_frameHistoryCursor), nullptr, 0.0f, 50.0f, ImVec2(0.0f, 60.0f));

        ImGui::Separator();
        ImGui::Text("Render FPS: %.1f", frame.render.renderFps);
        ImGui::Text("Render Avg FPS: %.1f", frame.render.renderAvgFps);
        ImGui::Text("Render Skip: %.1f%%", frame.render.renderSkipPercent);
    }

    if (ImGui::CollapsingHeader("Frame Pacing", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::Text("Present Avg: %.2f ms", frame.render.presentAvgMs);
        ImGui::Text("Present P95: %.2f ms", frame.render.presentP95Ms);
        ImGui::Text("Present P99: %.2f ms", frame.render.presentP99Ms);
        ImGui::Text("Present Jitter (stddev): %.2f ms", frame.render.presentJitterMs);
    }

    if (ImGui::CollapsingHeader("CPU Breakdown", ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (frame.cpuSamples.empty())
        {
            ImGui::TextDisabled("No CPU samples");
        }
        else
        {
            for (const Runtime::ProfileSample& sample : frame.cpuSamples)
            {
                ImGui::Text("%s: %.3f ms", sample.name.c_str(), sample.durationMs);
            }
        }
    }

    if (ImGui::CollapsingHeader("GPU Breakdown", ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (frame.gpuSamples.empty())
        {
            ImGui::TextDisabled("No GPU samples");
        }
        else
        {
            for (const Runtime::ProfileSample& sample : frame.gpuSamples)
            {
                ImGui::Text("%s: %.3f ms", sample.name.c_str(), sample.durationMs);
            }
        }
    }

    if (ImGui::CollapsingHeader("Post Processing", ImGuiTreeNodeFlags_DefaultOpen))
    {
        DrawMetric("SSAO (CPU)", frame.cpuSamples, "SSAO");
        DrawMetric("SSAO (GPU)", frame.gpuSamples, "SSAO");
        DrawMetric("SSAO Gather (GPU)", frame.gpuSamples, "SSAO Gather");
        DrawMetric("SSAO Blur (GPU)", frame.gpuSamples, "SSAO Blur");
        DrawMetric("SSAO Composite (GPU)", frame.gpuSamples, "SSAO Composite");
        DrawMetric("Fog (CPU)", frame.cpuSamples, "Fog");
        DrawMetric("Fog (GPU)", frame.gpuSamples, "Fog");
        DrawMetric("Blur (CPU)", frame.cpuSamples, "Blur");
        DrawMetric("Blur (GPU)", frame.gpuSamples, "Blur");
        DrawMetric("FXAA (CPU)", frame.cpuSamples, "FXAA");
        DrawMetric("FXAA (GPU)", frame.gpuSamples, "FXAA");
        DrawMetric("SMAA (CPU)", frame.cpuSamples, "SMAA");
        DrawMetric("SMAA (GPU)", frame.gpuSamples, "SMAA");
    }

    if (ImGui::CollapsingHeader("Editor", ImGuiTreeNodeFlags_DefaultOpen))
    {
        DrawMetric("Main Loop (CPU)", frame.cpuSamples, "Editor Main Loop");
        DrawMetric("ImGui (CPU)", frame.cpuSamples, "Editor ImGui");
        DrawMetric("Panels (CPU)", frame.cpuSamples, "Editor Panels");
        DrawMetric("ImGui Render (GPU)", frame.gpuSamples, "ImGui");
    }

    if (ImGui::CollapsingHeader("Ray Tracing", ImGuiTreeNodeFlags_DefaultOpen))
    {
        DrawMetric("RayShadows (GPU)", frame.gpuSamples, "RayShadows");
        DrawMetric("TLAS Build (CPU)", frame.cpuSamples, "TLAS Build");
        DrawMetric("TLAS Build (GPU)", frame.gpuSamples, "TLAS Build");
    }

    if (ImGui::CollapsingHeader("Ray Tracing Stats", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::Text("TLAS Instances: %u", frame.rayTracing.tlasInstances);
        ImGui::Text("BLAS Count: %u", frame.rayTracing.blasCount);
        ImGui::Text("Avg Triangles/BLAS: %.1f", frame.rayTracing.avgTrianglesPerBlas);
        ImGui::Text("Max Triangles/BLAS: %u", frame.rayTracing.maxTrianglesPerBlas);
        ImGui::Text("Ray Queries/Frame: %u", frame.rayTracing.rayQueriesPerFrame);
        ImGui::Text("Shadow Rays/Frame: %u", frame.rayTracing.shadowRaysPerFrame);
    }

    ImGui::End();
}

} // namespace Genesis::Editor
