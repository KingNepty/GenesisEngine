# ============================================================================
# Genesis Editor — Scene Editor Application
# ============================================================================
# Separate executable from Sandbox. Provides a docking ImGui editor with
# hierarchy, inspector, viewport, console panels, gizmos, undo/redo, and
# play/stop mode.
# ============================================================================

add_executable(GenesisEditor
    Private/Main.cpp
    Private/EditorPch.h
    Private/EditorApp.cpp
    Private/EditorState.cpp
    Private/EditorSelectionSystem.cpp
    Private/EditorAssets.cpp
    Private/EditorCamera.cpp
    Private/EditorIconManager.cpp
    Private/PreviewRenderer.cpp
    Private/UndoRedo.cpp
    Private/Gizmos.cpp
    Private/SubMeshProxy.cpp
    Private/EditorPreferences.cpp
    Private/GizmoRenderer.cpp
    Private/EntityNaming.cpp
    Private/MaterialFile.cpp
    Private/ImGuiPanelHelpers.cpp
    Private/Panels/HierarchyPanel.cpp
    Private/Panels/InspectorPanel.cpp
    Private/Panels/ViewportPanel.cpp
    Private/Panels/ConsolePanel.cpp
    Private/Panels/AssetBrowserPanel.cpp
    Private/Panels/MaterialEditorPanel.cpp
    Private/Panels/AnimationGraphPanel.cpp
    Private/Panels/FlowGraphPanel.cpp
    Private/Graph/GraphEditor.cpp
    Private/Graph/UniversalGraphEditor.cpp
    Private/VisualScript/NodeRegistry.cpp
    Private/Panels/AnimatorStateMachinePanel.cpp
    Private/Panels/AnimatorBlendTreePanel.cpp
    Private/Panels/RenderSettingsPanel.cpp
    Private/Panels/PostProcessSettingsPanel.cpp
    Private/Panels/ImportSettingsPanel.cpp
    Private/Panels/ProfilerPanel.cpp
    Include/Genesis/Editor/EditorApp.h
    Include/Genesis/Editor/EditorState.h
    Include/Genesis/Editor/EditorSelectionSystem.h
    Include/Genesis/Editor/EditorAssets.h
    Include/Genesis/Editor/EditorCamera.h
    Include/Genesis/Editor/EditorIconManager.h
    Include/Genesis/Editor/PreviewRenderer.h
    Include/Genesis/Editor/UndoRedo.h
    Include/Genesis/Editor/Gizmos.h
    Include/Genesis/Editor/SubMeshProxy.h
    Include/Genesis/Editor/EditorPreferences.h
    Include/Genesis/Editor/GizmoRenderer.h
    Include/Genesis/Editor/EntityNaming.h
    Include/Genesis/Editor/AssetDragDropPayload.h
    Include/Genesis/Editor/MaterialFile.h
    Include/Genesis/Editor/ImGuiPanelHelpers.h
    Include/Genesis/Editor/Panels/HierarchyPanel.h
    Include/Genesis/Editor/Panels/InspectorPanel.h
    Include/Genesis/Editor/Panels/ViewportPanel.h
    Include/Genesis/Editor/Panels/ConsolePanel.h
    Include/Genesis/Editor/Panels/AssetBrowserPanel.h
    Include/Genesis/Editor/Panels/MaterialEditorPanel.h
    Include/Genesis/Editor/Panels/AnimationGraphPanel.h
    Include/Genesis/Editor/Panels/FlowGraphPanel.h
    Include/Genesis/Editor/Graph/GraphEditor.h
    Include/Genesis/Editor/Graph/GraphEditorState.h
    Include/Genesis/Editor/Graph/UniversalGraphEditor.h
    Include/Genesis/Editor/Graph/UniversalGraphEditorState.h
    Include/Genesis/Editor/VisualScript/NodeRegistry.h
    Include/Genesis/Editor/Panels/AnimatorStateMachinePanel.h
    Include/Genesis/Editor/Panels/AnimatorBlendTreePanel.h
    Include/Genesis/Editor/Panels/RenderSettingsPanel.h
    Include/Genesis/Editor/Panels/PostProcessSettingsPanel.h
    Include/Genesis/Editor/Panels/ImportSettingsPanel.h
    Include/Genesis/Editor/Panels/ProfilerPanel.h
)

target_include_directories(GenesisEditor
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Include"
)

target_precompile_headers(GenesisEditor
    PRIVATE
        "$<$<COMPILE_LANGUAGE:CXX>:${CMAKE_CURRENT_SOURCE_DIR}/Private/EditorPch.h>"
)

target_link_libraries(GenesisEditor
    PRIVATE
        Genesis::Runtime
        imgui_impl
    stb_headers
)

add_dependencies(GenesisEditor CompileShaders)

set_target_properties(GenesisEditor PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    FOLDER "Editor"
    VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

# Avoid LNK1168 when a previous instance is still running.
if(WIN32)
    add_custom_command(TARGET GenesisEditor PRE_LINK
        COMMAND powershell -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command "if (Get-Process -Name GenesisEditor -ErrorAction SilentlyContinue) { Stop-Process -Name GenesisEditor -Force }"
        VERBATIM
    )
endif()

# Copy runtime content needed for output-folder launches.
add_custom_command(TARGET GenesisEditor POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/Shaders"
        "$<TARGET_FILE_DIR:GenesisEditor>/Shaders"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/Include/Genesis/Editor/Assets/Fonts"
        "${CMAKE_SOURCE_DIR}/Fonts"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/Include/Genesis/Editor/Assets/Fonts"
        "$<TARGET_FILE_DIR:GenesisEditor>/Fonts"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/assets/fonts/fa-solid-900.ttf"
        "${CMAKE_SOURCE_DIR}/Fonts/fa-solid-900.ttf"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/assets/fonts/fa-solid-900.ttf"
        "$<TARGET_FILE_DIR:GenesisEditor>/Fonts/fa-solid-900.ttf"
    COMMENT "Copying editor runtime content to executable output"
    VERBATIM
)
