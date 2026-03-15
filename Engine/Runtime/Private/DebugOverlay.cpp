/// @file DebugOverlay.cpp
/// @brief Implementation of the ImGui debug overlay (Phase 11.8).

#include <Genesis/Runtime/DebugOverlay.h>
#include <Genesis/Runtime/EngineContext.h>
#include <Genesis/Runtime/EngineConfig.h>
#include <Genesis/Runtime/MainLoop.h>

#include <Genesis/Core/Log/Log.h>
#include <Genesis/Core/Memory/SystemAllocator.h>
#include <Genesis/Core/Memory/FrameAllocator.h>
#include <Genesis/Platform/Platform.h>
#include <Genesis/Platform/Timer.h>
#include <Genesis/Platform/Input.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/ECS/SystemScheduler.h>
#include <Genesis/Scene/LightComponent.h>
#include <Genesis/Renderer/Renderer.h>

#include <imgui.h>

#include <cstdio>
#include <cstring>

namespace Genesis::Runtime
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Core;
} // anonymous namespace

void DebugOverlay::Initialize(EngineContext& ctx)
{
    (void)ctx;
    m_visible = true;
    m_fpsHistoryIndex = 0;
    m_fpsSmoothed = 0.0f;
    m_logWriteIndex = 0;
    m_logCount = 0;
    m_logAutoScroll = true;

    std::memset(m_fpsHistory, 0, sizeof(m_fpsHistory));
    std::memset(m_logEntries, 0, sizeof(m_logEntries));

    m_initialized = true;
    GEN_LOG_INFO(kLogCategory, "[DebugOverlay] Initialized");
}

void DebugOverlay::Shutdown()
{
    m_initialized = false;
    GEN_LOG_INFO(kLogCategory, "[DebugOverlay] Shutdown");
}

void DebugOverlay::Draw(EngineContext& ctx)
{
    if (!m_initialized) { return; }

    if (ctx.platform != nullptr && ctx.renderer != nullptr)
    {
        auto& input = ctx.platform->GetInput();
        Render::RTShadowFeatureToggles toggles = ctx.renderer->GetRTShadowFeatureToggles();
        bool togglesChanged = false;

        if (input.IsKeyPressed(Platform::Key::F2))
        {
            toggles.enableVisibility = !toggles.enableVisibility;
            togglesChanged = true;
        }
        if (input.IsKeyPressed(Platform::Key::F3))
        {
            toggles.enableTemporalAccumulation = !toggles.enableTemporalAccumulation;
            togglesChanged = true;
        }
        if (input.IsKeyPressed(Platform::Key::F4))
        {
            toggles.enableSpatialFilter = !toggles.enableSpatialFilter;
            togglesChanged = true;
        }
        if (input.IsKeyPressed(Platform::Key::F5))
        {
            toggles.enableIntensityRemap = !toggles.enableIntensityRemap;
            togglesChanged = true;
        }
        if (input.IsKeyPressed(Platform::Key::F6))
        {
            toggles = {};
            togglesChanged = true;
        }

        if (togglesChanged)
        {
            ctx.renderer->SetRTShadowFeatureToggles(toggles);
        }
    }

    // Toggle visibility with F1
    if (ctx.platform != nullptr &&
        ctx.platform->GetInput().IsKeyPressed(Platform::Key::F1))
    {
        m_visible = !m_visible;
    }

    if (!m_visible) { return; }

    // Main debug window
    ImGuiWindowFlags windowFlags =
        ImGuiWindowFlags_NoFocusOnAppearing |
        ImGuiWindowFlags_NoNav;

    ImGui::SetNextWindowPos(ImVec2(10.0f, 10.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(340.0f, 480.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowBgAlpha(0.85f);

    if (ImGui::Begin("Genesis Debug", &m_visible, windowFlags))
    {
        DrawPerformancePanel(ctx);

        if (ImGui::CollapsingHeader("Memory", ImGuiTreeNodeFlags_DefaultOpen))
        {
            DrawMemoryPanel(ctx);
        }

        if (ImGui::CollapsingHeader("ECS", ImGuiTreeNodeFlags_DefaultOpen))
        {
            DrawECSPanel(ctx);
        }

        if (ImGui::CollapsingHeader("Shadows (RT Debug)", ImGuiTreeNodeFlags_DefaultOpen))
        {
            DrawShadowPanel(ctx);
        }

        if (ImGui::CollapsingHeader("Log Viewer"))
        {
            DrawLogViewer();
        }
    }
    ImGui::End();
}

// ── Performance Panel ───────────────────────────────────────────────────────

void DebugOverlay::DrawPerformancePanel(EngineContext& ctx)
{
    f32 fps = 0.0f;
    f32 dt  = 0.0f;

    if (ctx.platform != nullptr)
    {
        fps = ctx.platform->GetTimer().FramesPerSecond();
        dt  = ctx.platform->GetTimer().DeltaTimeF();
    }

    // Update FPS history ring buffer
    m_fpsHistory[m_fpsHistoryIndex] = fps;
    m_fpsHistoryIndex = (m_fpsHistoryIndex + 1) % 120;

    // Exponential moving average
    m_fpsSmoothed = m_fpsSmoothed * 0.95f + fps * 0.05f;

    // FPS display
    ImVec4 fpsColor;
    if (m_fpsSmoothed >= 60.0f)
    {
        fpsColor = ImVec4(0.0f, 1.0f, 0.0f, 1.0f);
    }
    else if (m_fpsSmoothed >= 30.0f)
    {
        fpsColor = ImVec4(1.0f, 1.0f, 0.0f, 1.0f);
    }
    else
    {
        fpsColor = ImVec4(1.0f, 0.0f, 0.0f, 1.0f);
    }

    ImGui::TextColored(fpsColor, "FPS: %.1f", static_cast<f64>(m_fpsSmoothed));
    ImGui::SameLine();
    ImGui::Text("(%.2f ms)", static_cast<f64>(dt) * 1000.0);

    // FPS graph
    ImGui::PlotLines("##fps", m_fpsHistory, 120, static_cast<i32>(m_fpsHistoryIndex),
                     nullptr, 0.0f, 120.0f, ImVec2(0.0f, 40.0f));

    ImGui::Separator();
}

// ── Memory Panel ────────────────────────────────────────────────────────────

void DebugOverlay::DrawMemoryPanel(EngineContext& ctx)
{
    // System Allocator stats
    if (ctx.systemAllocator != nullptr)
    {
        usize allocCount = ctx.systemAllocator->GetAllocationCount();
        usize allocBytes = ctx.systemAllocator->GetAllocatedBytes();

        ImGui::Text("System Allocator:");
        ImGui::Indent();
        ImGui::Text("Allocations: %zu", allocCount);

        if (allocBytes < 1024)
        {
            ImGui::Text("Allocated: %zu B", allocBytes);
        }
        else if (allocBytes < 1024 * 1024)
        {
            ImGui::Text("Allocated: %.1f KB", static_cast<f64>(allocBytes) / 1024.0);
        }
        else
        {
            ImGui::Text("Allocated: %.2f MB", static_cast<f64>(allocBytes) / (1024.0 * 1024.0));
        }
        ImGui::Unindent();
    }

    // Frame Allocator stats
    if (ctx.frameAllocator != nullptr)
    {
        usize used     = ctx.frameAllocator->GetAllocatedBytes();
        usize capacity = ctx.frameAllocator->GetBufferCapacity();
        f32 usagePercent = capacity > 0 ? static_cast<f32>(used) / static_cast<f32>(capacity) : 0.0f;

        ImGui::Text("Frame Allocator:");
        ImGui::Indent();
        ImGui::Text("Buffer: %u / 2", ctx.frameAllocator->GetCurrentBufferIndex());
        ImGui::Text("Used: %.1f KB / %.1f MB (%.1f%%)",
                    static_cast<f64>(used) / 1024.0,
                    static_cast<f64>(capacity) / (1024.0 * 1024.0),
                    static_cast<f64>(usagePercent) * 100.0);
        ImGui::ProgressBar(usagePercent, ImVec2(-1.0f, 0.0f));
        ImGui::Unindent();
    }
}

// ── ECS Panel ───────────────────────────────────────────────────────────────

void DebugOverlay::DrawECSPanel(EngineContext& ctx)
{
    if (ctx.registry != nullptr)
    {
        ImGui::Text("Entities: %u", ctx.registry->GetEntityCount());
    }
    else
    {
        ImGui::TextDisabled("ECS Registry: N/A");
    }

    if (ctx.scheduler != nullptr)
    {
        ImGui::Text("Systems: %u", ctx.scheduler->GetSystemCount());
        ImGui::Text("Stages:  %u", ctx.scheduler->GetStageCount());
    }
    else
    {
        ImGui::TextDisabled("Scheduler: N/A");
    }
}

// ── Log Viewer ──────────────────────────────────────────────────────────────

void DebugOverlay::DrawLogViewer()
{
    ImGui::Checkbox("Auto-scroll", &m_logAutoScroll);
    ImGui::SameLine();
    if (ImGui::Button("Clear"))
    {
        m_logCount = 0;
        m_logWriteIndex = 0;
    }

    ImGui::BeginChild("LogScrollArea", ImVec2(0.0f, 150.0f), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_HorizontalScrollbar);

    // Show ImGui demo log for now — real log integration would hook into
    // the Genesis Log system's sink architecture. For Phase 11.8, we display
    // a basic "Engine started" message and ImGui's IO stats.
    ImGuiIO& io = ImGui::GetIO();
    ImGui::Text("Display: %.0f x %.0f", static_cast<f64>(io.DisplaySize.x),
                static_cast<f64>(io.DisplaySize.y));
    ImGui::Text("Framerate: %.1f FPS (%.3f ms/frame)",
                static_cast<f64>(io.Framerate),
                static_cast<f64>(1000.0f / io.Framerate));
    ImGui::Text("Vertices: %d, Indices: %d", io.MetricsRenderVertices, io.MetricsRenderIndices);

    // Display stored log entries
    u32 startIdx = (m_logCount >= kMaxLogEntries) ? m_logWriteIndex : 0;
    u32 count    = (m_logCount < kMaxLogEntries) ? m_logCount : kMaxLogEntries;

    for (u32 i = 0; i < count; ++i)
    {
        u32 idx = (startIdx + i) % kMaxLogEntries;
        const LogEntry& entry = m_logEntries[idx];

        ImVec4 color;
        switch (entry.severity)
        {
            case 0: // Trace
            case 1: // Debug
                color = ImVec4(0.5f, 0.5f, 0.5f, 1.0f);
                break;
            case 2: // Info
                color = ImVec4(0.8f, 0.8f, 0.8f, 1.0f);
                break;
            case 3: // Warn
                color = ImVec4(1.0f, 1.0f, 0.0f, 1.0f);
                break;
            case 4: // Error
            case 5: // Fatal
                color = ImVec4(1.0f, 0.3f, 0.3f, 1.0f);
                break;
            default:
                color = ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
                break;
        }

        ImGui::TextColored(color, "%s", entry.text);
    }

    if (m_logAutoScroll && ImGui::GetScrollY() >= ImGui::GetScrollMaxY())
    {
        ImGui::SetScrollHereY(1.0f);
    }

    ImGui::EndChild();
}

// ── Shadow Panel (Phase 15) ─────────────────────────────────────────────────

void DebugOverlay::DrawShadowPanel(EngineContext& ctx)
{
    if (ctx.renderer != nullptr)
    {
        ImGui::TextDisabled("Shortcuts: F2 Vis, F3 Temporal, F4 Spatial, F5 Remap, F6 Reset");

        Render::RTShadowFeatureToggles toggles = ctx.renderer->GetRTShadowFeatureToggles();

        bool changed = false;
        changed |= ImGui::Checkbox("RT Visibility", &toggles.enableVisibility);
        changed |= ImGui::Checkbox("Temporal Accum", &toggles.enableTemporalAccumulation);
        changed |= ImGui::Checkbox("Spatial Filter", &toggles.enableSpatialFilter);
        changed |= ImGui::Checkbox("Intensity Remap", &toggles.enableIntensityRemap);

        ImGui::Separator();
        ImGui::TextDisabled("Ray Shadow Culling");
        changed |= ImGui::Checkbox("Light Distance Culling", &toggles.enableLightDistanceCulling);
        changed |= ImGui::Checkbox("N.L Backface Culling", &toggles.enableBackfaceCulling);
        changed |= ImGui::Checkbox("Screen-Space Light Culling", &toggles.enableScreenSpaceLightCulling);
        changed |= ImGui::Checkbox("Shadow Distance Culling", &toggles.enableShadowDistanceCulling);
        changed |= ImGui::Checkbox("Light Shadow Flags", &toggles.enableLightShadowFlags);
        changed |= ImGui::Checkbox("Small Object / Small Light Culling", &toggles.enableSmallObjectLightCulling);
        changed |= ImGui::Checkbox("Shadow LOD", &toggles.enableShadowLod);
        changed |= ImGui::Checkbox("Skip Rays Fully Lit", &toggles.enableSkipRaysFullyLit);

        if (changed)
        {
            ctx.renderer->SetRTShadowFeatureToggles(toggles);
        }

        ImGui::Separator();
    }

    if (ctx.registry == nullptr)
    {
        ImGui::TextDisabled("No ECS registry");
        return;
    }

    bool foundLight = false;
    ECS::Query<ECS::Read<Scene::DirectionalLightComponent>> lightQuery(*ctx.registry);
    lightQuery.ForEach(
        [&foundLight](const Scene::DirectionalLightComponent& light)
        {
            foundLight = true;

            ImGui::Text("Directional Light");
            ImGui::Indent();
            ImGui::Text("Direction: (%.2f, %.2f, %.2f)",
                static_cast<f64>(light.direction.x),
                static_cast<f64>(light.direction.y),
                static_cast<f64>(light.direction.z));
            ImGui::Text("Color:     (%.2f, %.2f, %.2f)",
                static_cast<f64>(light.color.x),
                static_cast<f64>(light.color.y),
                static_cast<f64>(light.color.z));
            ImGui::Text("Intensity: %.2f", static_cast<f64>(light.intensity));
            ImGui::Separator();

            if (light.castShadows)
            {
                ImGui::TextColored(ImVec4(0.4f, 1.0f, 0.4f, 1.0f), "Shadows: ON");
                ImGui::Text("  Cascades:    %u", Scene::kMaxShadowCascades);
                ImGui::Text("  Atlas:       %u x %u",
                    Scene::kShadowAtlasSize, Scene::kShadowAtlasSize);
                ImGui::Text("  Cascade Res: %u x %u",
                    Scene::kShadowCascadeResolution, Scene::kShadowCascadeResolution);
                ImGui::Text("  Bias:        %.4f", static_cast<f64>(light.shadowBias));
                ImGui::Text("  Normal Bias: %.4f", static_cast<f64>(light.shadowNormalBias));
                ImGui::Text("  Lambda:      %.2f", static_cast<f64>(light.cascadeSplitLambda));
                ImGui::Text("  Distance:    %.1f", static_cast<f64>(light.shadowDistance));
            }
            else
            {
                ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "Shadows: OFF");
            }

            ImGui::Unindent();
        });

    if (!foundLight)
    {
        ImGui::TextDisabled("No directional light in scene");
    }
}

} // namespace Genesis::Runtime
