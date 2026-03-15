/// @file EngineContext.cpp
/// @brief Implementation of EngineContext convenience accessors.

#include <Genesis/Runtime/EngineContext.h>

#include <Genesis/Core/Assert.h>
#include <Genesis/Platform/Platform.h>

namespace Genesis::Runtime
{

[[nodiscard]] Platform::Timer& EngineContext::GetTimer() const
{
    GEN_ASSERT(platform != nullptr, "EngineContext: platform is null");
    return platform->GetTimer();
}

[[nodiscard]] Platform::Window& EngineContext::GetWindow() const
{
    GEN_ASSERT(platform != nullptr, "EngineContext: platform is null");
    return platform->GetWindow();
}

[[nodiscard]] Platform::Input& EngineContext::GetInput() const
{
    GEN_ASSERT(platform != nullptr, "EngineContext: platform is null");
    return platform->GetInput();
}

} // namespace Genesis::Runtime
