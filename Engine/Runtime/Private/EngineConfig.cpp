/// @file EngineConfig.cpp
/// @brief Implementation of EngineConfig loading and command-line parsing.

#include <Genesis/Runtime/EngineConfig.h>

#include <Genesis/Core/Log/Log.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <vector>
#include <string>

namespace Genesis::Runtime
{

namespace
{

static constexpr auto kLogCategory = Core::Log::Category::Core;

/// @brief Parses a key=value integer from a command-line argument.
/// @param arg The argument string (e.g., "--width=1920").
/// @param prefix The prefix to match (e.g., "--width=").
/// @param outValue Output value if prefix matches.
/// @return true if the prefix matched and the value was parsed.
bool ParseIntArg(const char* arg, const char* prefix, u32& outValue)
{
    usize prefixLen = std::strlen(prefix);
    if (std::strncmp(arg, prefix, prefixLen) == 0)
    {
        outValue = static_cast<u32>(std::atoi(arg + prefixLen));
        return true;
    }
    return false;
}

bool ParseStringArg(const char* arg, const char* prefix, const char*& outValue)
{
    usize prefixLen = std::strlen(prefix);
    if (std::strncmp(arg, prefix, prefixLen) == 0)
    {
        outValue = arg + prefixLen;
        return true;
    }
    return false;
}

/// @brief Checks if a command-line argument matches a flag exactly.
bool MatchFlag(const char* arg, const char* flag)
{
    return std::strcmp(arg, flag) == 0;
}

void PushUniquePath(std::vector<std::filesystem::path>& candidates,
                    const std::filesystem::path& candidate)
{
    const std::filesystem::path normalized = candidate.lexically_normal();
    for (const std::filesystem::path& existing : candidates)
    {
        if (existing == normalized)
        {
            return;
        }
    }
    candidates.push_back(normalized);
}

[[nodiscard]] std::vector<std::filesystem::path> BuildConfigSearchCandidates(const char* filePath)
{
    const char* configuredPath = (filePath != nullptr && filePath[0] != '\0')
        ? filePath
        : "engine.cfg";

    const std::filesystem::path requested(configuredPath);
    std::vector<std::filesystem::path> candidates;
    candidates.reserve(16);

    if (requested.is_absolute())
    {
        PushUniquePath(candidates, requested);
        return candidates;
    }

    PushUniquePath(candidates, requested);

    std::error_code ec;
    std::filesystem::path probe = std::filesystem::current_path(ec);
    if (ec || probe.empty())
    {
        return candidates;
    }

    while (!probe.empty())
    {
        PushUniquePath(candidates, probe / requested);

        const std::filesystem::path parent = probe.parent_path();
        if (parent == probe)
        {
            break;
        }
        probe = parent;
    }

    return candidates;
}

} // anonymous namespace

[[nodiscard]] EngineConfig EngineConfig::LoadFromFile(const char* filePath)
{
    EngineConfig config{};

    const char* configuredPath = (filePath != nullptr && filePath[0] != '\0')
        ? filePath
        : "engine.cfg";
    const std::filesystem::path requestedPath(configuredPath);
    const bool explicitPathRequest = requestedPath.is_absolute() || requestedPath.has_parent_path();

    // Phase 11: Config file loading uses a simple key=value text format.
    // For now, attempt to open the file and parse basic settings.
    // Falls back to defaults if the file doesn't exist or can't be parsed.
    FILE* file = nullptr;
    std::filesystem::path resolvedPath;
    const std::vector<std::filesystem::path> candidates = BuildConfigSearchCandidates(filePath);
    for (const std::filesystem::path& candidate : candidates)
    {
        const std::string candidateUtf8 = candidate.string();
        file = std::fopen(candidateUtf8.c_str(), "r");
        if (file != nullptr)
        {
            resolvedPath = candidate;
            break;
        }
    }

    if (!file)
    {
        if (explicitPathRequest)
        {
            GEN_LOG_WARN(kLogCategory,
                         "Config file '%s' not found - using defaults",
                         configuredPath);
        }
        return config;
    }

    const std::string resolvedPathUtf8 = resolvedPath.string();
    GEN_LOG_INFO(kLogCategory, "Loading config from '%s'", resolvedPathUtf8.c_str());

    char line[256] = {};
    while (std::fgets(line, sizeof(line), file))
    {
        // Skip comments and empty lines
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r' || line[0] == '\0')
        {
            continue;
        }

        // Remove trailing newline
        usize len = std::strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
        {
            line[--len] = '\0';
        }

        // Parse key=value pairs
        char key[128] = {};
        char value[128] = {};
        if (std::sscanf(line, "%127[^=]=%127s", key, value) == 2)
        {
            if (std::strcmp(key, "window_width") == 0)
            {
                config.windowWidth = static_cast<u32>(std::atoi(value));
            }
            else if (std::strcmp(key, "window_height") == 0)
            {
                config.windowHeight = static_cast<u32>(std::atoi(value));
            }
            else if (std::strcmp(key, "fullscreen") == 0)
            {
                config.windowFullscreen = (std::strcmp(value, "true") == 0 || std::strcmp(value, "1") == 0);
            }
            else if (std::strcmp(key, "vsync") == 0)
            {
                config.rendererVsync = (std::strcmp(value, "true") == 0 || std::strcmp(value, "1") == 0);
            }
            else if (std::strcmp(key, "worker_threads") == 0)
            {
                config.workerThreadCount = static_cast<u32>(std::atoi(value));
            }
            else if (std::strcmp(key, "frame_alloc_size_mb") == 0)
            {
                config.frameAllocatorSize = static_cast<usize>(std::atoi(value)) * 1024 * 1024;
            }
            else if (std::strcmp(key, "fixed_timestep") == 0)
            {
                config.fixedTimestep = std::atof(value);
            }
            else if (std::strcmp(key, "validation") == 0)
            {
                config.rendererValidationLayers = (std::strcmp(value, "true") == 0 || std::strcmp(value, "1") == 0);
            }
            else if (std::strcmp(key, "imgui") == 0)
            {
                config.enableImGui = (std::strcmp(value, "true") == 0 || std::strcmp(value, "1") == 0);
            }
            else if (std::strcmp(key, "window_title") == 0)
            {
                // NOTE: windowTitle points to static storage, so custom titles
                // from file are not supported in this simple parser. The title
                // can be overridden programmatically after loading.
                GEN_LOG_DEBUG(kLogCategory, "Config: ignoring window_title (use programmatic API)");
            }
            else if (std::strcmp(key, "startup_scene") == 0)
            {
                // NOTE: startupScenePath points to static storage. Use --scene=
                // to provide a runtime path override with process-lifetime storage.
                GEN_LOG_DEBUG(kLogCategory, "Config: ignoring startup_scene (use --scene=PATH)");
            }
            else
            {
                GEN_LOG_WARN(kLogCategory, "Config: unknown key '%s'", key);
            }
        }
    }

    std::fclose(file);
    GEN_LOG_INFO(kLogCategory, "Config loaded: %ux%u, vsync=%s, workers=%u",
                 config.windowWidth, config.windowHeight,
                 config.rendererVsync ? "on" : "off",
                 config.workerThreadCount);

    return config;
}

void EngineConfig::ApplyCommandLineOverrides(int argc, char* argv[])
{
    for (int i = 1; i < argc; ++i)
    {
        const char* arg = argv[i];

        u32 intVal = 0;
        if (ParseIntArg(arg, "--width=", intVal))
        {
            windowWidth = intVal;
        }
        else if (ParseIntArg(arg, "--height=", intVal))
        {
            windowHeight = intVal;
        }
        else if (ParseIntArg(arg, "--workers=", intVal))
        {
            workerThreadCount = intVal;
        }
        else if (ParseStringArg(arg, "--scene=", startupScenePath))
        {
            // Path pointer references argv storage for process lifetime.
        }
        else if (MatchFlag(arg, "--fullscreen"))
        {
            windowFullscreen = true;
        }
        else if (MatchFlag(arg, "--no-vsync"))
        {
            rendererVsync = false;
        }
        else if (MatchFlag(arg, "--no-validation"))
        {
            rendererValidationLayers = false;
        }
        else if (MatchFlag(arg, "--no-imgui"))
        {
            enableImGui = false;
        }
        // Unknown flags silently ignored (may be consumed by game code)
    }
}

} // namespace Genesis::Runtime
