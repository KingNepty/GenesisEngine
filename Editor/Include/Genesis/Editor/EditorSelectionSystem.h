#pragma once

/// @file EditorSelectionSystem.h
/// @brief Editor-only selection orchestration for click, box selection, and debug overlays.

#include <Genesis/Core/Math/AABB.h>
#include <Genesis/Core/Types.h>
#include <Genesis/ECS/Entity.h>

#include <unordered_map>
#include <vector>

namespace Genesis::ECS { class Registry; }
namespace Genesis::Render
{
enum class EditorSelectionDebugView : u8;
class Renderer;
}
namespace Genesis::Scene { struct Camera; }

namespace Genesis::Editor
{

struct EditorPreferences;
struct EditorState;

struct SelectionState
{
    ECS::Entity             hovered = ECS::Entity::Invalid();
    std::vector<ECS::Entity> selected{};
};

class EditorSelectionSystem
{
public:
    static constexpr u32 kInvalidSubMeshIndex = 0xFFFFFFFFu;

    struct VisibleRenderable
    {
        u32         objectId = 0;
        ECS::Entity entity = ECS::Entity::Invalid();
        u32         subMeshIndex = kInvalidSubMeshIndex;
        AABB        worldBounds{};
    };

    struct VisibleEntityBounds
    {
        ECS::Entity entity = ECS::Entity::Invalid();
        AABB        worldBounds{};
    };

    void SyncFromEditorState(const EditorState& state);
    void ApplyToEditorState(EditorState& state);
    void Validate(const ECS::Registry& registry);

    void BeginRenderableRegistration();
    [[nodiscard]] u32 RegisterRenderable(ECS::Entity entity,
                                         u32 subMeshIndex,
                                         const AABB& worldBounds);

    [[nodiscard]] bool HasSelection() const;
    [[nodiscard]] bool HasPendingPick() const { return m_pickRequested; }
    [[nodiscard]] ECS::Entity PrimarySelection() const;
    [[nodiscard]] u32 PrimarySubMeshIndex() const;
    [[nodiscard]] const SelectionState& State() const { return m_state; }
    [[nodiscard]] const std::vector<VisibleEntityBounds>& VisibleEntityBoundsList() const { return m_visibleEntities; }
    [[nodiscard]] Render::EditorSelectionDebugView DebugView() const;
    [[nodiscard]] bool ShowProjectedAabbs() const { return m_showProjectedAabbs; }

    void SetSingle(ECS::Entity entity, u32 subMeshIndex = kInvalidSubMeshIndex);
    void Clear();

    [[nodiscard]] bool IsEntitySelected(ECS::Entity entity) const;
    [[nodiscard]] bool IsRenderableSelected(ECS::Entity entity, u32 subMeshIndex) const;
    [[nodiscard]] bool ResolveObjectId(u32 objectId,
                                       ECS::Entity& outEntity,
                                       u32& outSubMeshIndex) const;

    void RequestPick(u32 viewportPixelX, u32 viewportPixelY);
    void ConsumeRendererPick(Render::Renderer& renderer,
                             ECS::Registry& registry,
                             EditorState& state);

    void BeginPointerDrag(f32 localMouseX, f32 localMouseY);
    void UpdatePointerDrag(f32 localMouseX, f32 localMouseY);
    [[nodiscard]] bool IsPointerDragActive() const { return m_dragActive; }
    [[nodiscard]] bool IsBoxSelecting() const;
    [[nodiscard]] bool FinishPointerDrag(const Scene::Camera& camera,
                                         EditorState& state,
                                         f32 viewportWidth,
                                         f32 viewportHeight);
    [[nodiscard]] bool ComputeSelectedScreenBounds(const Scene::Camera& camera,
                                                   f32 viewportWidth,
                                                   f32 viewportHeight,
                                                   f32 paddingPixels,
                                                   u32& outX,
                                                   u32& outY,
                                                   u32& outWidth,
                                                   u32& outHeight) const;

    void DrawViewportOverlay(const Scene::Camera& camera,
                             const EditorPreferences& preferences,
                             f32 viewportScreenX,
                             f32 viewportScreenY,
                             f32 viewportWidth,
                             f32 viewportHeight) const;

    void ToggleIdBufferDebug();
    void ToggleMaskDebug();
    void ToggleProjectedAabbs();

private:
    struct StableRenderableKey
    {
        u32 entityIndex = 0;
        u32 entityGeneration = 0;
        u32 subMeshIndex = kInvalidSubMeshIndex;

        [[nodiscard]] bool operator==(const StableRenderableKey& rhs) const
        {
            return entityIndex == rhs.entityIndex
                && entityGeneration == rhs.entityGeneration
                && subMeshIndex == rhs.subMeshIndex;
        }
    };

    struct StableRenderableKeyHash
    {
        [[nodiscard]] usize operator()(const StableRenderableKey& key) const
        {
            const u64 packedA = (static_cast<u64>(key.entityGeneration) << 32ull)
                | static_cast<u64>(key.entityIndex);
            const u64 packedB = static_cast<u64>(key.subMeshIndex) ^ 0x9E3779B97F4A7C15ull;
            const u64 mixed = packedA ^ (packedB + 0x9E3779B97F4A7C15ull + (packedA << 6ull) + (packedA >> 2ull));
            return static_cast<usize>(mixed);
        }
    };

    [[nodiscard]] bool ContainsEntity(ECS::Entity entity) const;
    [[nodiscard]] bool IsExternalSelectionChange(const EditorState& state) const;

    SelectionState m_state{};
    std::vector<VisibleRenderable> m_visibleRenderables{};
    std::vector<VisibleEntityBounds> m_visibleEntities{};
    std::vector<ECS::Entity>       m_boxSelectionScratch{};
    std::unordered_map<StableRenderableKey, u32, StableRenderableKeyHash> m_stableObjectIds{};
    std::unordered_map<u32, usize> m_visibleIndexByObjectId{};
    std::unordered_map<u64, usize> m_visibleEntityIndexByKey{};

    ECS::Entity m_lastAppliedPrimary = ECS::Entity::Invalid();
    u32         m_lastAppliedSubMeshIndex = kInvalidSubMeshIndex;
    u32         m_primarySubMeshIndex = kInvalidSubMeshIndex;
    u32         m_nextStableObjectId = 1;

    bool m_pickRequested = false;
    u32  m_pickPixelX = 0;
    u32  m_pickPixelY = 0;

    bool m_dragActive = false;
    f32  m_dragStartX = 0.0f;
    f32  m_dragStartY = 0.0f;
    f32  m_dragCurrentX = 0.0f;
    f32  m_dragCurrentY = 0.0f;

    bool m_showProjectedAabbs = false;
    bool m_showIdBufferDebug = false;
    bool m_showMaskDebug = false;
};

} // namespace Genesis::Editor
