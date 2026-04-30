#pragma once

/// @file EditorApp.h
/// @brief Main editor application — owns all editor subsystems and runs the editor loop.

#include <Genesis/Core/Types.h>
#include <Genesis/Editor/EditorState.h>
#include <Genesis/Editor/EditorSelectionSystem.h>
#include <Genesis/Editor/EditorCamera.h>
#include <Genesis/Editor/UndoRedo.h>
#include <Genesis/Editor/Gizmos.h>
#include <Genesis/Editor/GizmoRenderer.h>
#include <Genesis/Editor/SubMeshProxy.h>
#include <Genesis/Editor/EditorPreferences.h>
#include <Genesis/Editor/Panels/HierarchyPanel.h>
#include <Genesis/Editor/Panels/InspectorPanel.h>
#include <Genesis/Editor/Panels/ViewportPanel.h>
#include <Genesis/Editor/Panels/ConsolePanel.h>
#include <Genesis/Editor/Panels/AssetBrowserPanel.h>
#include <Genesis/Editor/Panels/MaterialEditorPanel.h>
#include <Genesis/Editor/Panels/AnimationGraphPanel.h>
#include <Genesis/Editor/Panels/AnimatorStateMachinePanel.h>
#include <Genesis/Editor/Panels/AnimatorBlendTreePanel.h>
#include <Genesis/Editor/Panels/ImportSettingsPanel.h>
#include <Genesis/Editor/Panels/RenderSettingsPanel.h>
#include <Genesis/Editor/Panels/PostProcessSettingsPanel.h>
#include <Genesis/Editor/Panels/ProfilerPanel.h>
#include <Genesis/Runtime/MaterialResolver.h>
#include <Genesis/Gameplay/GameplayWorld.h>
#include <Genesis/Gameplay/InputActionMap.h>
#include <filesystem>
#include <string>
#include <vector>

namespace Genesis::Runtime
{
struct EngineConfig;
struct EngineContext;
class ModuleManager;
class AssetManager;
class LuaScriptSystem;
class AnimatorEventSystem;
} // namespace Genesis::Runtime

namespace Genesis::ECS { class Registry; }
namespace Genesis::Asset { class AssetDatabase; }
namespace Genesis::Asset { class AssetImporter; }
namespace Genesis::Platform { class FileWatcher; }
namespace Genesis::Render { class Renderer; }
namespace Genesis::Render { enum class EditorViewportDebugView : u8; }
namespace Genesis::Physics { class CharacterControllerSystem; }
namespace Genesis::Physics { class OrbitCameraSystem; }
namespace Genesis::Gameplay { class AbilitySystem; }
namespace Genesis::Scene { class AnimatorSystem; }
namespace Genesis::Scene { class AnimationSystem; }

namespace Genesis::Editor
{

/// @brief Main editor application.
///
/// Initializes engine modules via ModuleManager, then runs the editor loop
/// with ImGui docking layout. Owns all editor-specific subsystems: panels,
/// camera, undo/redo, gizmos, preferences.
///
/// Usage:
/// @code
///   EditorApp editor;
///   editor.Initialize(config);
///   editor.Run();
///   editor.Shutdown();
/// @endcode
class EditorApp
{
public:
    EditorApp() = default;
    ~EditorApp() = default;

    EditorApp(const EditorApp&) = delete;
    EditorApp& operator=(const EditorApp&) = delete;

    /// @brief Initializes the editor and all engine subsystems.
    /// @param config Engine startup configuration.
    /// @return true on success.
    [[nodiscard]] bool Initialize(Runtime::EngineConfig& config);

    /// @brief Runs the editor main loop (blocks until quit).
    void Run();

    /// @brief Shuts down the editor and all engine subsystems.
    void Shutdown();

    /// @brief Requests the editor to quit at the end of the current frame.
    void RequestQuit() { m_quitRequested = true; }

private:
    /// @brief Processes one frame of editor logic and rendering.
    void RunFrame();

    /// @brief Draws the main menu bar.
    void DrawMenuBar();

    /// @brief Draws centered play controls below the main menu bar.
    void DrawPlayModeToolbar();

    /// @brief Sets up the ImGui docking space.
    void BeginDockSpace();

    /// @brief Handles keyboard shortcuts (Ctrl+Z, Ctrl+Y, etc.).
    void ProcessShortcuts();

    /// @brief Draws the FPS/stats overlay according to user preferences.
    void DrawOverlay();

    /// @brief Enters play mode — snapshots scene state, begins simulation.
    void EnterPlayMode();

    /// @brief Exits play mode — restores snapshotted scene state.
    void ExitPlayMode();

    /// @brief Pauses fixed-step simulation while remaining in play mode.
    void PausePlayMode();

    /// @brief Resumes fixed-step simulation in play mode.
    void ResumePlayMode();

    /// @brief Queues a single fixed simulation step while paused.
    void StepPlayMode();

    /// @brief Applies play-mode mouse capture state (hidden, locked, relative when enabled).
    void SetPlayModeMouseCapture(bool enabled);

    /// @brief Clones editor state into a dedicated runtime world and boots play pipeline.
    [[nodiscard]] bool BeginRuntimePlaySession();

    /// @brief Ends runtime play pipeline and restores editor world as active.
    void EndRuntimePlaySession();

    /// @brief Builds a default gameplay action map used by runtime play sessions.
    void BuildDefaultRuntimeActionMap();

    /// @brief Snapshots the entire scene state for play/stop restoration.
    void SnapshotScene();

    /// @brief Restores scene state from the snapshot.
    void RestoreScene();

    /// @brief Clears the current registry and creates a completely empty scene.
    void CreateNewEmptyScene();

    /// @brief Loads a scene file into the active registry.
    [[nodiscard]] bool OpenSceneFromPath(const char* scenePath);

    /// @brief Saves the current scene to an explicit path.
    [[nodiscard]] bool SaveSceneToPath(const char* scenePath);

    /// @brief Saves current scene to current path or prompts Save As when unset.
    [[nodiscard]] bool SaveCurrentScene();

    /// @brief Returns true when path targets immutable shipped default scene.
    [[nodiscard]] bool IsProtectedDefaultScenePath(const char* scenePath) const;

    /// @brief Duplicates the selected entity and its core components.
    void DuplicateSelectedEntity();

    /// @brief Saves the selected entity hierarchy as a .gfab prefab.
    [[nodiscard]] bool CreatePrefabFromSelectedEntity(const std::filesystem::path& destinationDirectory);

    /// @brief Creates an empty entity with Transform and selects it.
    void CreateEmptyEntity();

    /// @brief Creates a primitive entity and selects it.
    void CreatePrimitiveEntity(i32 primitiveTypeRaw);

    /// @brief Creates light entities and selects them.
    void CreateDirectionalLightEntity();
    void CreatePointLightEntity();
    void CreateSpotLightEntity();
    void CreateCameraEntity();
    void CreateSkylightEntity();
    void CreateSkyboxEntity();
    void CreateParticleSystemEntity();

    /// @brief Imports one or more external assets into destination directory.
    bool ImportAssetsToDirectory(const std::filesystem::path& destinationDirectory);

    /// @brief Draws modal import options for pending batch imports.
    void DrawImportOptionsModal();

    /// @brief Resolves a material albedo texture AssetID to a renderer bindless slot.
    [[nodiscard]] u32 ResolveMaterialTextureIndex(const Scene::MaterialComponent& material,
                                                  Render::Renderer& renderer);

    /// @brief Resolves emissive texture AssetID to a bindless slot (~0 = use albedo slot in shader).
    [[nodiscard]] u32 ResolveEmissiveTextureIndex(const Scene::MaterialComponent& material,
                                                  Render::Renderer& renderer);
    void SubmitBoundsSelectionVisualization(Render::Renderer& renderer);
    void SubmitParticleShapeVisualization(Render::Renderer& renderer);
    void SubmitColliderVisualization(Render::Renderer& renderer);
    void SubmitOrbitCameraDistanceVisualization(Render::Renderer& renderer);
    void SubmitCameraPlaneVisualization(Render::Renderer& renderer);

    /// @brief Loads/saves the Open Recent list.
    void LoadRecentScenes();
    void SaveRecentScenes() const;
    void AddRecentScene(const char* scenePath);

    /// @brief Loads panel visibility preferences from disk.
    void LoadPanelLayoutPreferences();

    /// @brief Saves panel visibility preferences to disk.
    void SavePanelLayoutPreferences() const;

    /// @brief Loads/saves editor preferences + settings panel values.
    void LoadEditorSettings();
    void SaveEditorSettings() const;

    struct EditorCameraState
    {
        CameraMode mode = CameraMode::Fly;
        Vec3 position = Vec3::Zero();
        Vec3 focusPoint = Vec3::Zero();
        f32 yaw = 0.0f;
        f32 pitch = 0.0f;
        f32 orbitDistance = 10.0f;
    };

    [[nodiscard]] EditorCameraState CaptureEditorCameraState() const;
    void ApplyEditorCameraState(const EditorCameraState& state);
    bool SaveSceneCameraStateToPath(const char* scenePath) const;
    bool LoadSceneCameraStateFromPath(const char* scenePath);

    // ── Engine ───────────────────────────────────────────────────────────
    Runtime::ModuleManager* m_modules = nullptr;
    Runtime::EngineContext* m_ctx     = nullptr;

    // ── Editor Subsystems ────────────────────────────────────────────────
    EditorState       m_state;
    EditorSelectionSystem m_selectionSystem;
    EditorCamera      m_camera;
    UndoRedoSystem    m_undoRedo;
    Gizmos            m_gizmos;
    GizmoRenderer     m_gizmoRenderer;
    SubMeshProxyStore m_subMeshProxyStore;
    EditorPreferences m_preferences;

    // ── Panels ───────────────────────────────────────────────────────────
    HierarchyPanel      m_hierarchyPanel;
    InspectorPanel      m_inspectorPanel;
    ViewportPanel       m_viewportPanel;
    ConsolePanel        m_consolePanel;
    AssetBrowserPanel   m_assetBrowserPanel;
    MaterialEditorPanel m_materialEditorPanel;
    AnimationGraphPanel m_animationGraphPanel;
    AnimatorStateMachinePanel m_animatorStateMachinePanel;
    AnimatorBlendTreePanel m_animatorBlendTreePanel;
    RenderSettingsPanel m_renderSettingsPanel;
    PostProcessSettingsPanel m_postProcessSettingsPanel;
    ImportSettingsPanel  m_importSettingsPanel;
    ProfilerPanel       m_profilerPanel;

    // ── Panel Visibility ────────────────────────────────────────────────
    bool m_showHierarchyPanel = true;
    bool m_showInspectorPanel = true;
    bool m_showViewportPanel = true;
    bool m_showConsolePanel = true;
    bool m_showAssetBrowserPanel = true;
    bool m_showMaterialEditorPanel = true;
    bool m_showAnimationSystemPanel = true;
    bool m_showRenderSettingsPanel = true;
    bool m_showPostProcessSettingsPanel = true;
    bool m_showImportSettingsPanel = true;
    bool m_showProfilerPanel = true;
    bool m_showCameraPlanes = false;
    Render::EditorViewportDebugView m_viewportDebugView = static_cast<Render::EditorViewportDebugView>(0);

    // ── Loop State ───────────────────────────────────────────────────────
    bool m_quitRequested = false;
    bool m_initialized   = false;
    u64  m_frameCount    = 0;

    u32 m_lastFbWidth  = 0;
    u32 m_lastFbHeight = 0;
    f64 m_playFixedAccumulator = 0.0;
    u32 m_pendingStepTicks = 0;

    // ── Play Mode Snapshot ───────────────────────────────────────────────
    bool  m_hasSnapshot = false;
    u8*   m_snapshotData = nullptr;
    usize m_snapshotSize = 0;

    ECS::Registry* m_editorRegistry = nullptr;
    ECS::Registry* m_runtimeRegistry = nullptr;
    Gameplay::GameplayWorld m_gameplayWorld{};
    Gameplay::InputActionMap m_runtimeActionMap{};

    // ── Asset Hot-Reload ─────────────────────────────────────────────────
    Runtime::AssetManager*   m_assetManager = nullptr;
    Asset::AssetDatabase*    m_assetDatabase = nullptr;
    Asset::AssetImporter*    m_assetImporter = nullptr;
    Platform::FileWatcher*   m_fileWatcher   = nullptr;
    Physics::CharacterControllerSystem* m_characterControllerSystem = nullptr;
    Physics::OrbitCameraSystem* m_orbitCameraSystem = nullptr;
    Gameplay::AbilitySystem* m_abilitySystem = nullptr;
    Runtime::LuaScriptSystem* m_luaScriptSystem = nullptr;
    Runtime::AnimatorEventSystem* m_animatorEventSystem = nullptr;
    Scene::AnimatorSystem* m_animatorSystem = nullptr;
    Scene::AnimationSystem* m_animationSystem = nullptr;

    std::filesystem::path m_ProjectRoot;
    std::filesystem::path m_ProjectAssetsRoot;
    std::filesystem::path m_PanelLayoutPath;
    std::filesystem::path m_RecentScenesPath;
    std::filesystem::path m_EditorSettingsPath;

    std::string m_cachedProjectRootStr; ///< Cached m_ProjectRoot.string() to avoid per-frame heap allocs.

    // Deferred batch import modal state.
    bool m_openImportOptionsModalNextFrame = false;
    std::filesystem::path m_pendingImportDestination;
    std::vector<std::string> m_pendingImportSourceFiles;
    Asset::ImportSettings m_pendingImportSettings{};

    EditorCameraState m_defaultSceneCameraState{};
    bool m_hasDefaultSceneCameraState = false;

    std::string m_currentScenePath;
    std::vector<std::string> m_recentScenes;
    Runtime::MaterialResolver m_materialResolver{};
};

} // namespace Genesis::Editor
