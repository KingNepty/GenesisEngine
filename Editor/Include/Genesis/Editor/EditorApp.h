#pragma once

/// @file EditorApp.h
/// @brief Main editor application — owns all editor subsystems and runs the editor loop.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/Vec3.h>
#include <Genesis/Asset/AssetID.h>
#include <Genesis/Editor/EditorState.h>
#include <Genesis/Editor/EditorSelectionSystem.h>
#include <Genesis/Editor/EditorCamera.h>
#include <Genesis/Editor/EditorIconManager.h>
#include <Genesis/Editor/PreviewRenderer.h>
#include <Genesis/Editor/UndoRedo.h>
#include <Genesis/Editor/Gizmos.h>
#include <Genesis/Editor/GizmoRenderer.h>
#include <Genesis/Editor/SubMeshProxy.h>
#include <Genesis/Editor/EditorPreferences.h>
#include <Genesis/Editor/PanelId.h>
#include <Genesis/Editor/Panels/HierarchyPanel.h>
#include <Genesis/Editor/Panels/InspectorPanel.h>
#include <Genesis/Editor/Panels/ViewportPanel.h>
#include <Genesis/Editor/Panels/ConsolePanel.h>
#include <Genesis/Editor/Panels/AssetBrowserPanel.h>
#include <Genesis/Editor/Panels/MaterialEditorPanel.h>
#include <Genesis/Editor/Panels/AnimationGraphPanel.h>
#include <Genesis/Editor/Panels/FlowGraphPanel.h>
#include <Genesis/Editor/Panels/AnimatorStateMachinePanel.h>
#include <Genesis/Editor/Panels/AnimatorBlendTreePanel.h>
#include <Genesis/Editor/Panels/ImportSettingsPanel.h>
#include <Genesis/Editor/Panels/RenderSettingsPanel.h>
#include <Genesis/Editor/Panels/PostProcessSettingsPanel.h>
#include <Genesis/Editor/Panels/ProfilerPanel.h>
#include <Genesis/Scene/TerrainComponent.h>
#include <Genesis/Scene/TerrainHeightmap.h>
#include <Genesis/Runtime/MaterialResolver.h>
#include <Genesis/Gameplay/GameplayWorld.h>
#include <Genesis/Gameplay/InputActionMap.h>
#include <filesystem>
#include <limits>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Genesis::Runtime
{
struct EngineConfig;
struct EngineContext;
class ModuleManager;
class AssetManager;
class LuaScriptSystem;
class AnimatorEventSystem;
class VisualScriptSystem;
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

enum class TerrainBuildTool : u8
{
    Sculpt = 0,
    Smooth,
    Flatten,
    Noise,
};

enum class TerrainBrushShape : u8
{
    Circle = 0,
    Square,
    AlphaTexture,
};

enum class TerrainBrushFalloff : u8
{
    Smooth = 0,
    Linear,
    Constant,
};

enum class TerrainSculptDirection : u8
{
    Raise = 0,
    Lower,
};

enum class TerrainFlattenMode : u8
{
    Both = 0,
    RaiseOnly,
    LowerOnly,
};

enum class TerrainFlattenTargetMode : u8
{
    BrushSample = 0,
    TargetHeight,
};

enum class TerrainNoiseMode : u8
{
    Both = 0,
    RaiseOnly,
    LowerOnly,
};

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

    /// @brief Draws the editor toolbar with save/tool controls and centered play controls.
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

    enum class EditorToolbarTool : u8
    {
        Selection = 0,
        Terrain,
        Foliage,
    };

    void SetActiveToolbarTool(EditorToolbarTool tool);
    [[nodiscard]] static const char* GetToolbarToolLabel(EditorToolbarTool tool);

    struct TerrainCreationState
    {
        enum class Mode : u8
        {
            CreateNew = 0,
            ImportData,
        };

        Mode mode = Mode::CreateNew;
        Scene::TerrainType terrainType = Scene::TerrainType::Static;

        Vec3 position = Vec3::Zero();
        Vec3 rotation = Vec3::Zero();
        Vec3 scale = Vec3::One();

        f32 width = 1000.0f;
        f32 length = 1000.0f;
        f32 maxHeight = 100.0f;
        f32 lodDistance = 80.0f;

        i32 heightResolution = 512;
        i32 detailResolution = 256;

        f32 chunkSize = 256.0f;
        f32 viewDistance = 2000.0f;
        i32 lodLevels = 4;
        f32 voxelSize = 1.0f;
        i32 chunkResolution = 129;
        f32 streamingRadius = 1024.0f;

        Asset::AssetID material = Asset::AssetID::Invalid();

        Scene::TerrainBaseHeightMode baseHeightMode = Scene::TerrainBaseHeightMode::Flat;
        Scene::TerrainNoiseSettings noiseSettings{};

        std::string heightmapPath{};
        bool flipX = false;
        bool flipZ = false;
        bool invertHeightmap = false;
        bool normalizeHeightmap = true;
        f32 importHeightScale = 1.0f;
        f32 importHeightOffset = 0.0f;
    };

    struct TerrainEditorState
    {
        enum class Tab : u8
        {
            Build = 0,
            Paint,
            Manage,
        };

        Tab activeTab = Tab::Build;
        TerrainBuildTool buildTool = TerrainBuildTool::Sculpt;
        f32 brushSize = 25.0f;
        f32 brushStrength = 0.5f;
        TerrainBrushShape brushShape = TerrainBrushShape::Circle;
        TerrainBrushFalloff brushFalloff = TerrainBrushFalloff::Smooth;
        TerrainSculptDirection sculptDirection = TerrainSculptDirection::Raise;
        bool useInvertShortcut = true;
        i32 smoothIterations = 1;
        f32 flattenTargetHeight = 0.0f;
        TerrainFlattenTargetMode flattenTargetMode = TerrainFlattenTargetMode::BrushSample;
        TerrainFlattenMode flattenMode = TerrainFlattenMode::Both;
        f32 noiseScale = 20.0f;
        f32 noiseStrength = 10.0f;
        TerrainNoiseMode noiseMode = TerrainNoiseMode::Both;
        u32 noiseSeed = 12345u;
        bool showChunkBoundsDebug = false;
        bool colorChunkBoundsByLodDebug = true;
        bool showHitPointDebug = false;
        bool showSurfaceNormalDebug = false;
        bool heightmapFlipX = false;
        bool heightmapFlipZ = false;
        bool heightmapInvert = false;
        bool heightmapImportNormalize = true;
        bool heightmapExportNormalize = false;
        f32 heightmapImportScale = 1.0f;
        f32 heightmapImportOffset = 0.0f;
        Scene::TerrainNoiseSettings heightmapNoiseSettings{};
        bool autoPlacementRebuildPending = false;
        double autoPlacementLastEditTime = 0.0;
    };

    struct TerrainBrushPreview
    {
        bool visible = false;

        Vec3 position = Vec3::Zero();
        Vec3 normal = Vec3::Up();

        f32 radius = 25.0f;
        f32 strength = 0.5f;
    };

    struct TerrainBrushStrokeState
    {
        bool active = false;
        ECS::Entity terrainEntity = ECS::Entity::Invalid();

        std::unordered_map<u32, f32> beforeHeights{};
        std::unordered_set<u32> modifiedIndices{};

        bool hasFlattenSampleHeight = false;
        f32 flattenSampleHeight = 0.0f;

        u32 minX = std::numeric_limits<u32>::max();
        u32 minZ = std::numeric_limits<u32>::max();
        u32 maxX = 0;
        u32 maxZ = 0;
    };

    struct TerrainPaintStrokeState
    {
        bool active = false;
        ECS::Entity terrainEntity = ECS::Entity::Invalid();

        std::unordered_map<u32, glm::vec4> beforeWeights{};
        std::unordered_set<u32> modifiedPixels{};
    };

    struct FoliageStrokeState
    {
        bool active = false;
        ECS::Entity terrainEntity = ECS::Entity::Invalid();
        u64 strokeId = 0ull;

        std::vector<Scene::FoliageInstance> addedInstances{};
        std::vector<Scene::FoliageInstance> removedInstances{};
    };

    struct FoliageEditorState
    {
        Scene::FoliagePlacementMode toolMode = Scene::FoliagePlacementMode::Paint;
        Scene::GrassMaskPaintMode grassMaskPaintMode = Scene::GrassMaskPaintMode::Exclusion;
        bool debugForceMaxGrassJitter = false;
        bool debugDisableGrassWind = false;
        bool debugForceSimpleGrassWind = false;
        bool showGrassRenderChunks = false;

        f32 brushSize = 8.0f;
        f32 brushStrength = 1.0f;
        f32 brushDensity = 1.0f;

        int selectedFoliageType = -1;
    };

    /// @brief Returns true when path targets immutable shipped default scene.
    [[nodiscard]] bool IsProtectedDefaultScenePath(const char* scenePath) const;

    void DrawTerrainPanel();
    void DrawSelectedTerrainUI(ECS::Entity terrainEntity);
    void DrawCreateNewTerrainUI();
    void DrawImportTerrainUI();
    void DrawTerrainBuildTab(Scene::TerrainComponent& terrain);
    void DrawTerrainPaintTab(Scene::TerrainComponent& terrain);
    void DrawTerrainManageTab(Scene::TerrainComponent& terrain);
    void DrawBrushSettings();
    void DrawTerrainPreview();
    void RenderTerrainBrushPreview(const TerrainBrushPreview& preview);
    void DrawTerrainBrushHud();
    void BeginTerrainBrushStroke(ECS::Entity terrainEntity);
    void RecordTerrainSampleBeforeEdit(Scene::TerrainComponent& terrain, u32 index, f32 currentHeight);
    void EndTerrainBrushStroke();
    void CancelTerrainBrushStroke();
    void BeginTerrainPaintStroke(ECS::Entity terrainEntity);
    void RecordTerrainPaintPixelBeforeEdit(Scene::TerrainComponent& terrain, u32 pixelIndex, const glm::vec4& currentWeight);
    void EndTerrainPaintStroke();
    void CancelTerrainPaintStroke();
    void BeginFoliageStroke(ECS::Entity terrainEntity);
    void RecordFoliageInstanceAdded(const Scene::FoliageInstance& instance);
    void RecordFoliageInstanceRemoved(const Scene::FoliageInstance& instance);
    void EndFoliageStroke();
    void CancelFoliageStroke();
    static void RecordTerrainSampleBeforeEditCallback(void* userData,
                                                      Scene::TerrainComponent& terrain,
                                                      u32 index,
                                                      f32 currentHeight);
    static void RecordTerrainPaintPixelBeforeEditCallback(void* userData,
                                                          Scene::TerrainComponent& terrain,
                                                          u32 pixelIndex,
                                                          const glm::vec4& currentWeight);
    static void RecordFoliageInstanceAddedCallback(void* userData,
                                                   const Scene::FoliageInstance& instance);
    static void RecordFoliageInstanceRemovedCallback(void* userData,
                                                     const Scene::FoliageInstance& instance);
    void CreateTerrainFromState(const TerrainCreationState& state);
    void SyncTerrainEntityPresentation(ECS::Entity terrainEntity);
    [[nodiscard]] bool IsTerrainEntitySelected() const;
    [[nodiscard]] bool IsTerrainCreationStateValid() const;
    [[nodiscard]] bool IsTerrainImportStateValid() const;
    void DrawFoliagePanel();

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
    void SubmitTerrainPreviewVisualization(Render::Renderer& renderer, f32 deltaTime);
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
    EditorIconManager m_toolbarIconManager;
    PreviewRenderer   m_terrainPreviewRenderer;

    // ── Panels ───────────────────────────────────────────────────────────
    HierarchyPanel      m_hierarchyPanel;
    InspectorPanel      m_inspectorPanel;
    ViewportPanel       m_viewportPanel;
    ConsolePanel        m_consolePanel;
    AssetBrowserPanel   m_assetBrowserPanel;
    MaterialEditorPanel m_materialEditorPanel;
    AnimationGraphPanel m_animationGraphPanel;
    FlowGraphPanel      m_flowGraphPanel;
    AnimatorStateMachinePanel m_animatorStateMachinePanel;
    AnimatorBlendTreePanel m_animatorBlendTreePanel;
    RenderSettingsPanel m_renderSettingsPanel;
    PostProcessSettingsPanel m_postProcessSettingsPanel;
    ImportSettingsPanel  m_importSettingsPanel;
    ProfilerPanel       m_profilerPanel;

    // ── Panel Visibility ────────────────────────────────────────────────
    bool m_panelVisible[static_cast<usize>(PanelId::Count)] = {
        true,  true,  true,  true,  true,  true,  true,  // Hierarchy through AnimationSystem
        true,  true,  true,  true,  false, false, true    // RenderSettings through Preferences
    };

    [[nodiscard]] bool& PanelVisible(PanelId id) { return m_panelVisible[static_cast<usize>(id)]; }
    [[nodiscard]] const bool& PanelVisible(PanelId id) const { return m_panelVisible[static_cast<usize>(id)]; }

    bool m_showCameraPlanes = false;
    EditorToolbarTool m_activeToolbarTool = EditorToolbarTool::Selection;
    Render::EditorViewportDebugView m_viewportDebugView = static_cast<Render::EditorViewportDebugView>(0);
    TerrainCreationState m_terrainCreationState{};
    TerrainEditorState m_terrainEditorState{};
    TerrainBrushPreview m_terrainBrushPreview{};
    TerrainBrushStrokeState m_terrainBrushStrokeState{};
    TerrainPaintStrokeState m_terrainPaintStrokeState{};
    FoliageStrokeState m_foliageStrokeState{};
    u64 m_nextFoliageStrokeId = 1ull;
    FoliageEditorState m_foliageEditorState{};
    bool m_terrainBrushHitValid = false;
    u32 m_terrainBrushSampleX = 0;
    u32 m_terrainBrushSampleZ = 0;
    u32 m_terrainBrushChunkX = 0;
    u32 m_terrainBrushChunkZ = 0;
    f32 m_terrainBrushHitDistance = 0.0f;
    ECS::Entity m_lastTerrainEditorEntity = ECS::Entity::Invalid();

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
    Runtime::VisualScriptSystem* m_visualScriptSystem = nullptr;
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
