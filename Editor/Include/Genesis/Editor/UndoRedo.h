#pragma once

/// @file UndoRedo.h
/// @brief Command pattern undo/redo system for editor actions.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/Vec3.h>
#include <Genesis/Core/Math/Quat.h>
#include <Genesis/Asset/AssetID.h>
#include <Genesis/ECS/Entity.h>
#include <Genesis/Scene/MeshComponent.h>
#include <Genesis/Scene/MaterialComponent.h>
#include <Genesis/Scene/LightComponent.h>
#include <Genesis/Scene/CameraComponent.h>
#include <Genesis/Scene/TerrainComponent.h>

#include <memory>
#include <vector>

namespace Genesis::ECS { class Registry; }
namespace Genesis::Asset { class AssetDatabase; }

namespace Genesis::Editor
{

class SubMeshProxyStore;
struct DeleteEntitySnapshot;

/// @brief Abstract base for undoable editor commands.
struct EditorCommand
{
    virtual ~EditorCommand() = default;
    virtual void Execute() = 0;
    virtual void Undo() = 0;

    EditorCommand* next = nullptr;
    EditorCommand* prev = nullptr;
};

/// @brief Command: modify an entity's local position.
struct SetPositionCommand final : EditorCommand
{
    ECS::Registry* registry = nullptr;
    ECS::Entity    entity   = ECS::Entity::Invalid();
    Vec3           oldValue = Vec3::Zero();
    Vec3           newValue = Vec3::Zero();

    void Execute() override;
    void Undo() override;
};

/// @brief Command: modify an entity's local rotation.
struct SetRotationCommand final : EditorCommand
{
    ECS::Registry* registry = nullptr;
    ECS::Entity    entity   = ECS::Entity::Invalid();
    Quat           oldValue = Quat::Identity();
    Quat           newValue = Quat::Identity();

    void Execute() override;
    void Undo() override;
};

/// @brief Command: modify an entity's local scale.
struct SetScaleCommand final : EditorCommand
{
    ECS::Registry* registry = nullptr;
    ECS::Entity    entity   = ECS::Entity::Invalid();
    Vec3           oldValue = Vec3::One();
    Vec3           newValue = Vec3::One();

    void Execute() override;
    void Undo() override;
};

/// @brief Command: modify a selected submesh proxy local position.
struct SetSubMeshProxyPositionCommand final : EditorCommand
{
    SubMeshProxyStore* proxyStore = nullptr;
    ECS::Entity        entity = ECS::Entity::Invalid();
    u32                subMeshIndex = 0;
    Vec3               oldValue = Vec3::Zero();
    Vec3               newValue = Vec3::Zero();

    void Execute() override;
    void Undo() override;
};

/// @brief Command: modify a selected submesh proxy local rotation.
struct SetSubMeshProxyRotationCommand final : EditorCommand
{
    SubMeshProxyStore* proxyStore = nullptr;
    ECS::Entity        entity = ECS::Entity::Invalid();
    u32                subMeshIndex = 0;
    Quat               oldValue = Quat::Identity();
    Quat               newValue = Quat::Identity();

    void Execute() override;
    void Undo() override;
};

/// @brief Command: modify a selected submesh proxy local scale.
struct SetSubMeshProxyScaleCommand final : EditorCommand
{
    SubMeshProxyStore* proxyStore = nullptr;
    ECS::Entity        entity = ECS::Entity::Invalid();
    u32                subMeshIndex = 0;
    Vec3               oldValue = Vec3::One();
    Vec3               newValue = Vec3::One();

    void Execute() override;
    void Undo() override;
};

/// @brief Command: create a new entity.
struct CreateEntityCommand final : EditorCommand
{
    ECS::Registry* registry    = nullptr;
    ECS::Entity    createdEntity = ECS::Entity::Invalid();

    void Execute() override;
    void Undo() override;
};

/// @brief Command: delete an entity.
struct DeleteEntityCommand final : EditorCommand
{
    ECS::Registry* registry = nullptr;
    ECS::Entity    entity   = ECS::Entity::Invalid();
    DeleteEntitySnapshot* snapshot = nullptr;

    ~DeleteEntityCommand() override;

    void Execute() override;
    void Undo() override;
};

/// @brief Command: spawn a mesh entity at a world position using logical AssetID.
struct SpawnMeshEntityCommand final : EditorCommand
{
    ECS::Registry*   registry = nullptr;
    const Asset::AssetDatabase* assetDatabase = nullptr;
    Asset::AssetID   meshAssetId = Asset::AssetID::Invalid();
    Vec3             worldPosition = Vec3::Zero();
    Quat             worldRotation = Quat::Identity();
    Vec3             worldScale = Vec3::One();
    ECS::Entity      createdEntity = ECS::Entity::Invalid();

    void Execute() override;
    void Undo() override;
};

/// @brief Command: add MeshComponent to an entity.
struct AddMeshComponentCommand final : EditorCommand
{
    ECS::Registry*         registry = nullptr;
    ECS::Entity            entity   = ECS::Entity::Invalid();
    Scene::MeshComponent   value{};

    void Execute() override;
    void Undo() override;
};

/// @brief Command: remove MeshComponent from an entity.
struct RemoveMeshComponentCommand final : EditorCommand
{
    ECS::Registry*         registry = nullptr;
    ECS::Entity            entity   = ECS::Entity::Invalid();
    Scene::MeshComponent   removedValue{};
    bool                   hasCapturedValue = false;

    void Execute() override;
    void Undo() override;
};

/// @brief Command: add DirectionalLightComponent to an entity.
struct AddDirectionalLightComponentCommand final : EditorCommand
{
    ECS::Registry*                    registry = nullptr;
    ECS::Entity                       entity   = ECS::Entity::Invalid();
    Scene::DirectionalLightComponent  value{};

    void Execute() override;
    void Undo() override;
};

/// @brief Command: remove DirectionalLightComponent from an entity.
struct RemoveDirectionalLightComponentCommand final : EditorCommand
{
    ECS::Registry*                    registry = nullptr;
    ECS::Entity                       entity   = ECS::Entity::Invalid();
    Scene::DirectionalLightComponent  removedValue{};
    bool                              hasCapturedValue = false;

    void Execute() override;
    void Undo() override;
};

/// @brief Command: add PointLightComponent to an entity.
struct AddPointLightComponentCommand final : EditorCommand
{
    ECS::Registry*              registry = nullptr;
    ECS::Entity                 entity   = ECS::Entity::Invalid();
    Scene::PointLightComponent  value{};

    void Execute() override;
    void Undo() override;
};

/// @brief Command: remove PointLightComponent from an entity.
struct RemovePointLightComponentCommand final : EditorCommand
{
    ECS::Registry*              registry = nullptr;
    ECS::Entity                 entity   = ECS::Entity::Invalid();
    Scene::PointLightComponent  removedValue{};
    bool                        hasCapturedValue = false;

    void Execute() override;
    void Undo() override;
};

/// @brief Command: add SpotLightComponent to an entity.
struct AddSpotLightComponentCommand final : EditorCommand
{
    ECS::Registry*             registry = nullptr;
    ECS::Entity                entity   = ECS::Entity::Invalid();
    Scene::SpotLightComponent  value{};

    void Execute() override;
    void Undo() override;
};

/// @brief Command: remove SpotLightComponent from an entity.
struct RemoveSpotLightComponentCommand final : EditorCommand
{
    ECS::Registry*             registry = nullptr;
    ECS::Entity                entity   = ECS::Entity::Invalid();
    Scene::SpotLightComponent  removedValue{};
    bool                       hasCapturedValue = false;

    void Execute() override;
    void Undo() override;
};

/// @brief Command: add SkylightComponent to an entity.
struct AddSkylightComponentCommand final : EditorCommand
{
    ECS::Registry*             registry = nullptr;
    ECS::Entity                entity   = ECS::Entity::Invalid();
    Scene::SkylightComponent   value{};

    void Execute() override;
    void Undo() override;
};

/// @brief Command: remove SkylightComponent from an entity.
struct RemoveSkylightComponentCommand final : EditorCommand
{
    ECS::Registry*             registry = nullptr;
    ECS::Entity                entity   = ECS::Entity::Invalid();
    Scene::SkylightComponent   removedValue{};
    bool                       hasCapturedValue = false;

    void Execute() override;
    void Undo() override;
};

/// @brief Command: add SkyboxComponent to an entity.
struct AddSkyboxComponentCommand final : EditorCommand
{
    ECS::Registry*            registry = nullptr;
    ECS::Entity               entity   = ECS::Entity::Invalid();
    Scene::SkyboxComponent    value{};

    void Execute() override;
    void Undo() override;
};

/// @brief Command: remove SkyboxComponent from an entity.
struct RemoveSkyboxComponentCommand final : EditorCommand
{
    ECS::Registry*            registry = nullptr;
    ECS::Entity               entity   = ECS::Entity::Invalid();
    Scene::SkyboxComponent    removedValue{};
    bool                      hasCapturedValue = false;

    void Execute() override;
    void Undo() override;
};

/// @brief Command: add CameraComponent to an entity.
struct AddCameraComponentCommand final : EditorCommand
{
    ECS::Registry*            registry = nullptr;
    ECS::Entity               entity   = ECS::Entity::Invalid();
    Scene::CameraComponent    value{};

    void Execute() override;
    void Undo() override;
};

/// @brief Command: remove CameraComponent from an entity.
struct RemoveCameraComponentCommand final : EditorCommand
{
    ECS::Registry*            registry = nullptr;
    ECS::Entity               entity   = ECS::Entity::Invalid();
    Scene::CameraComponent    removedValue{};
    bool                      hasCapturedValue = false;

    void Execute() override;
    void Undo() override;
};

/// @brief Command: add MaterialComponent to an entity.
struct AddMaterialComponentCommand final : EditorCommand
{
    ECS::Registry*            registry = nullptr;
    ECS::Entity               entity   = ECS::Entity::Invalid();
    Scene::MaterialComponent  value{};

    void Execute() override;
    void Undo() override;
};

/// @brief Command: remove MaterialComponent from an entity.
struct RemoveMaterialComponentCommand final : EditorCommand
{
    ECS::Registry*            registry = nullptr;
    ECS::Entity               entity   = ECS::Entity::Invalid();
    Scene::MaterialComponent  removedValue{};
    bool                      hasCapturedValue = false;

    void Execute() override;
    void Undo() override;
};

/// @brief Command: apply a compact terrain height edit delta.
struct TerrainHeightEditCommand final : EditorCommand
{
    ECS::Registry* registry = nullptr;
    ECS::Entity    terrainEntity = ECS::Entity::Invalid();

    std::vector<u32> indices{};
    std::vector<f32> beforeHeights{};
    std::vector<f32> afterHeights{};

    u32 minX = 0;
    u32 minZ = 0;
    u32 maxX = 0;
    u32 maxZ = 0;

    void Execute() override;
    void Undo() override;
};

/// @brief Command: apply a compact terrain paint weight edit delta.
struct TerrainPaintEditCommand final : EditorCommand
{
    ECS::Registry* registry = nullptr;
    ECS::Entity terrainEntity = ECS::Entity::Invalid();

    std::vector<u32> pixelIndices{};
    std::vector<glm::vec4> beforeWeights{};
    std::vector<glm::vec4> afterWeights{};

    void Execute() override;
    void Undo() override;
};

/// @brief Command: apply compact foliage instance add/remove deltas.
struct FoliageEditCommand final : EditorCommand
{
    ECS::Registry* registry = nullptr;
    ECS::Entity terrainEntity = ECS::Entity::Invalid();

    std::vector<Scene::FoliageInstance> addedInstances{};
    std::vector<Scene::FoliageInstance> removedInstances{};

    void Execute() override;
    void Undo() override;
};

/// @brief Manages the undo/redo command stack.
///
/// All editor mutations go through this system to enable undo/redo.
/// Commands are heap-allocated; the UndoRedoSystem owns them.
class UndoRedoSystem
{
public:
    UndoRedoSystem() = default;
    ~UndoRedoSystem();

    UndoRedoSystem(const UndoRedoSystem&) = delete;
    UndoRedoSystem& operator=(const UndoRedoSystem&) = delete;

    /// @brief Executes a command and pushes it onto the undo stack.
    /// @param cmd Ownership transferred to UndoRedoSystem.
    void Execute(EditorCommand* cmd);

    /// @brief Undoes the most recent command.
    void Undo();

    /// @brief Redoes the most recently undone command.
    void Redo();

    /// @brief Returns true if there are commands to undo.
    [[nodiscard]] bool CanUndo() const { return m_undoCount > 0; }

    /// @brief Returns true if there are commands to redo.
    [[nodiscard]] bool CanRedo() const { return m_redoCount > 0; }

    /// @brief Returns the number of undoable commands.
    [[nodiscard]] u32 GetUndoCount() const { return m_undoCount; }

    /// @brief Returns the number of redoable commands.
    [[nodiscard]] u32 GetRedoCount() const { return m_redoCount; }

    /// @brief Clears all undo/redo history and frees commands.
    void Clear();

private:
    static constexpr u32 kMaxHistory = 256;
    std::unique_ptr<EditorCommand> m_commands[kMaxHistory] = {};
    u32 m_current    = 0;
    u32 m_undoCount  = 0;
    u32 m_redoCount  = 0;
    u32 m_totalCount = 0;
};

} // namespace Genesis::Editor
