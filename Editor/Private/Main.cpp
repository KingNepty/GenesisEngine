/// @file Main.cpp
/// @brief Genesis Editor entry point.

#include <Genesis/Editor/EditorApp.h>
#include <Genesis/Runtime/EngineConfig.h>
#include <Genesis/Core/Log/Log.h>

int main(int argc, char* argv[])
{
    using namespace Genesis;

    Runtime::EngineConfig config = Runtime::EngineConfig::LoadFromFile("engine.cfg");
    config.ApplyCommandLineOverrides(argc, argv);
    config.enableImGui = true;
    config.windowTitle = "Genesis Editor";
    config.windowWidth  = 1600;
    config.windowHeight = 900;

    Editor::EditorApp editor;
    if (!editor.Initialize(config))
    {
        GEN_LOG_FATAL(Core::Log::Category::Editor, "Failed to initialize Genesis Editor");
        return 1;
    }

    editor.Run();
    editor.Shutdown();

    return 0;
}
