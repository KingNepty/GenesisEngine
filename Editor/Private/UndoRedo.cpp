/// @file UndoRedo.cpp
/// @brief Command-pattern undo/redo system implementation.

#include <Genesis/Editor/UndoRedo.h>
#include <Genesis/Editor/SubMeshProxy.h>
#include <Genesis/Editor/EntityNaming.h>
#include <Genesis/Asset/AssetDatabase.h>
#include <Genesis/Asset/GenaReader.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Scene/MeshComponent.h>
#include <Genesis/Scene/SkeletalAnimationComponent.h>
#include <Genesis/Physics/PhysicsComponents.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Log/Log.h>

#include <fstream>
#include <filesystem>
#include <vector>

namespace Genesis::Editor
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Editor;

[[nodiscard]] bool CanMutateTransform(ECS::Registry* registry, ECS::Entity entity)
{
    return registry != nullptr
        && registry->IsAlive(entity)
        && registry->HasComponent<Scene::TransformComponent>(entity);
}

[[nodiscard]] static std::filesystem::path ResolveRuntimePath(const char* runtimePath)
{
    if (runtimePath == nullptr || runtimePath[0] == '\0')
    {
        return {};
    }

    std::filesystem::path direct(runtimePath);
    if (direct.is_absolute() && std::filesystem::exists(direct))
    {
        return direct;
    }

    std::filesystem::path probe = std::filesystem::current_path();
    for (u32 i = 0; i < 8; ++i)
    {
        const std::filesystem::path candidate = probe / direct;
        if (std::filesystem::exists(candidate))
        {
            return candidate;
        }

        if (!probe.has_parent_path())
        {
            break;
        }
        probe = probe.parent_path();
    }

    return direct;
}

[[nodiscard]] static bool TryResolveMeshBoundsFromAsset(const Asset::AssetDescriptor& descriptor,
                                                        Vec3& outCenter,
                                                        Vec3& outHalfExtents)
{
    std::filesystem::path runtimePath = ResolveRuntimePath(descriptor.runtimePath);
    if (runtimePath.empty() || !std::filesystem::exists(runtimePath))
    {
        return false;
    }

    std::ifstream file(runtimePath, std::ios::binary | std::ios::ate);
    if (!file.is_open())
    {
        return false;
    }

    const std::streamsize size = file.tellg();
    if (size <= 0)
    {
        return false;
    }

    std::vector<u8> bytes(static_cast<usize>(size));
    file.seekg(0, std::ios::beg);
    if (!file.read(reinterpret_cast<char*>(bytes.data()), size))
    {
        return false;
    }

    const auto docResult = Asset::ParseGenaDocument(Span<const u8>(bytes.data(), bytes.size()));
    if (docResult.IsError())
    {
        return false;
    }

    const auto meshResult = Asset::ParseGenaMesh(docResult.Value());
    if (meshResult.IsError())
    {
        return false;
    }

    const Asset::GenaMeshView mesh = meshResult.Value();
    if (mesh.subMeshCount == 0 || !mesh.HasSubMeshBounds())
    {
        return false;
    }

    AABB localBounds{};
    for (u32 i = 0; i < mesh.subMeshCount; ++i)
    {
        localBounds.Expand(mesh.GetSubMeshBounds(i));
    }

    if (!localBounds.IsValid())
    {
        return false;
    }

    outCenter = localBounds.Center();
    outHalfExtents = localBounds.Extents();
    return true;
}

static void MaybeAddGeneratedMeshCollider(ECS::Registry& registry,
                                          ECS::Entity entity,
                                          Asset::AssetID meshAssetId,
                                          const Asset::AssetDatabase* assetDatabase)
{
    if (!meshAssetId.IsValid() || assetDatabase == nullptr)
    {
        return;
    }

    const Asset::AssetDescriptor* descriptor = assetDatabase->FindByID(meshAssetId);
    if (descriptor == nullptr || descriptor->assetType != Asset::GenaAssetType::Mesh)
    {
        return;
    }

    if (!descriptor->meshSettings.generateCollisions)
    {
        return;
    }

    Vec3 centerOffset = Vec3::Zero();
    Vec3 halfExtents = Vec3(0.5f);
    static_cast<void>(TryResolveMeshBoundsFromAsset(*descriptor, centerOffset, halfExtents));
    halfExtents = Vec3::Max(halfExtents, Vec3(0.001f));

    Physics::ColliderComponent* collider = registry.TryGetComponent<Physics::ColliderComponent>(entity);
    if (collider == nullptr)
    {
        Physics::ColliderComponent generated{};
        generated.type = Physics::ColliderType::Mesh;
        generated.centerOffset = centerOffset;
        generated.useMeshBounds = true;
        generated.meshBoundsHalfExtents = halfExtents;
        generated.halfExtents = halfExtents;
        std::snprintf(generated.meshRuntimePath,
                      sizeof(generated.meshRuntimePath),
                      "%s",
                      descriptor->runtimePath);
        generated.dirty = true;
        registry.AddComponent<Physics::ColliderComponent>(entity, generated);
        return;
    }

    collider->type = Physics::ColliderType::Mesh;
    collider->centerOffset = centerOffset;
    collider->useMeshBounds = true;
    collider->meshBoundsHalfExtents = halfExtents;
    collider->halfExtents = halfExtents;
    std::snprintf(collider->meshRuntimePath,
                  sizeof(collider->meshRuntimePath),
                  "%s",
                  descriptor->runtimePath);
    collider->dirty = true;
}
} // anonymous namespace

// ── UndoRedoSystem ──────────────────────────────────────────────────────────

UndoRedoSystem::~UndoRedoSystem()
{
    Clear();
}

void UndoRedoSystem::Execute(EditorCommand* cmd)
{
    GEN_ASSERT(cmd != nullptr, "UndoRedoSystem::Execute: null command");

    // Discard any redo history beyond the current position.
    for (u32 i = 0; i < m_redoCount; ++i)
    {
        const u32 idx = (m_current + i) % kMaxHistory;
        m_commands[idx].reset();
    }
    m_redoCount = 0;

    // If we've hit the ring buffer limit, the oldest entry is overwritten.
    if (m_totalCount >= kMaxHistory)
    {
        m_commands[m_current].reset();
    }

    m_commands[m_current].reset(cmd);
    cmd->Execute();

    m_current = (m_current + 1) % kMaxHistory;
    if (m_undoCount < kMaxHistory)
    {
        ++m_undoCount;
    }
    if (m_totalCount < kMaxHistory)
    {
        ++m_totalCount;
    }
}

void UndoRedoSystem::Undo()
{
    if (m_undoCount == 0)
    {
        return;
    }

    m_current = (m_current + kMaxHistory - 1) % kMaxHistory;
    EditorCommand* const cmd = m_commands[m_current].get();
    if (cmd == nullptr)
    {
        GEN_LOG_WARN(kLogCategory,
                     "[UndoRedo] Skipped null undo command at slot %u (undo=%u redo=%u)",
                     m_current,
                     m_undoCount,
                     m_redoCount);
        --m_undoCount;
        return;
    }

    cmd->Undo();
    --m_undoCount;
    ++m_redoCount;

    GEN_LOG_INFO(kLogCategory, "[UndoRedo] Undo (undo=%u redo=%u)", m_undoCount, m_redoCount);
}

void UndoRedoSystem::Redo()
{
    if (m_redoCount == 0)
    {
        return;
    }

    EditorCommand* const cmd = m_commands[m_current].get();
    if (cmd == nullptr)
    {
        GEN_LOG_WARN(kLogCategory,
                     "[UndoRedo] Skipped null redo command at slot %u (undo=%u redo=%u)",
                     m_current,
                     m_undoCount,
                     m_redoCount);
        m_current = (m_current + 1) % kMaxHistory;
        --m_redoCount;
        return;
    }

    cmd->Execute();
    m_current = (m_current + 1) % kMaxHistory;
    ++m_undoCount;
    --m_redoCount;

    GEN_LOG_INFO(kLogCategory, "[UndoRedo] Redo (undo=%u redo=%u)", m_undoCount, m_redoCount);
}

void UndoRedoSystem::Clear()
{
    for (u32 i = 0; i < kMaxHistory; ++i)
    {
        m_commands[i].reset();
    }
    m_current    = 0;
    m_undoCount  = 0;
    m_redoCount  = 0;
    m_totalCount = 0;

    GEN_LOG_INFO(kLogCategory, "[UndoRedo] History cleared");
}

// ── SetPositionCommand ──────────────────────────────────────────────────────

void SetPositionCommand::Execute()
{
    if (!CanMutateTransform(registry, entity))
    {
        return;
    }
    auto& tx = registry->GetComponent<Scene::TransformComponent>(entity);
    tx.localPosition = newValue;
    tx.dirty = true;
}

void SetPositionCommand::Undo()
{
    if (!CanMutateTransform(registry, entity))
    {
        return;
    }
    auto& tx = registry->GetComponent<Scene::TransformComponent>(entity);
    tx.localPosition = oldValue;
    tx.dirty = true;
}

// ── SetRotationCommand ──────────────────────────────────────────────────────

void SetRotationCommand::Execute()
{
    if (!CanMutateTransform(registry, entity))
    {
        return;
    }
    auto& tx = registry->GetComponent<Scene::TransformComponent>(entity);
    tx.localRotation = newValue;
    tx.dirty = true;
}

void SetRotationCommand::Undo()
{
    if (!CanMutateTransform(registry, entity))
    {
        return;
    }
    auto& tx = registry->GetComponent<Scene::TransformComponent>(entity);
    tx.localRotation = oldValue;
    tx.dirty = true;
}

// ── SetScaleCommand ─────────────────────────────────────────────────────────

void SetScaleCommand::Execute()
{
    if (!CanMutateTransform(registry, entity))
    {
        return;
    }
    auto& tx = registry->GetComponent<Scene::TransformComponent>(entity);
    tx.localScale = newValue;
    tx.dirty = true;
}

void SetScaleCommand::Undo()
{
    if (!CanMutateTransform(registry, entity))
    {
        return;
    }
    auto& tx = registry->GetComponent<Scene::TransformComponent>(entity);
    tx.localScale = oldValue;
    tx.dirty = true;
}

// ── Submesh proxy transform commands ──────────────────────────────────────

void SetSubMeshProxyPositionCommand::Execute()
{
    GEN_ASSERT(proxyStore != nullptr, "SetSubMeshProxyPositionCommand: null store");
    SubMeshProxyTransform value = proxyStore->Get(entity, subMeshIndex);
    value.localPosition = newValue;
    proxyStore->Set(entity, subMeshIndex, value);
}

void SetSubMeshProxyPositionCommand::Undo()
{
    GEN_ASSERT(proxyStore != nullptr, "SetSubMeshProxyPositionCommand: null store");
    SubMeshProxyTransform value = proxyStore->Get(entity, subMeshIndex);
    value.localPosition = oldValue;
    proxyStore->Set(entity, subMeshIndex, value);
}

void SetSubMeshProxyRotationCommand::Execute()
{
    GEN_ASSERT(proxyStore != nullptr, "SetSubMeshProxyRotationCommand: null store");
    SubMeshProxyTransform value = proxyStore->Get(entity, subMeshIndex);
    value.localRotation = newValue;
    proxyStore->Set(entity, subMeshIndex, value);
}

void SetSubMeshProxyRotationCommand::Undo()
{
    GEN_ASSERT(proxyStore != nullptr, "SetSubMeshProxyRotationCommand: null store");
    SubMeshProxyTransform value = proxyStore->Get(entity, subMeshIndex);
    value.localRotation = oldValue;
    proxyStore->Set(entity, subMeshIndex, value);
}

void SetSubMeshProxyScaleCommand::Execute()
{
    GEN_ASSERT(proxyStore != nullptr, "SetSubMeshProxyScaleCommand: null store");
    SubMeshProxyTransform value = proxyStore->Get(entity, subMeshIndex);
    value.localScale = newValue;
    proxyStore->Set(entity, subMeshIndex, value);
}

void SetSubMeshProxyScaleCommand::Undo()
{
    GEN_ASSERT(proxyStore != nullptr, "SetSubMeshProxyScaleCommand: null store");
    SubMeshProxyTransform value = proxyStore->Get(entity, subMeshIndex);
    value.localScale = oldValue;
    proxyStore->Set(entity, subMeshIndex, value);
}

// ── CreateEntityCommand ─────────────────────────────────────────────────────

void CreateEntityCommand::Execute()
{
    GEN_ASSERT(registry != nullptr, "CreateEntityCommand: null registry");
    createdEntity = registry->CreateEntity();
    AssignUniqueEntityName(createdEntity, *registry, "Entity");
}

void CreateEntityCommand::Undo()
{
    GEN_ASSERT(registry != nullptr, "CreateEntityCommand: null registry");
    if (createdEntity.IsValid())
    {
        registry->DestroyEntity(createdEntity);
        createdEntity = ECS::Entity::Invalid();
    }
}

// ── DeleteEntityCommand ─────────────────────────────────────────────────────

void DeleteEntityCommand::Execute()
{
    GEN_ASSERT(registry != nullptr, "DeleteEntityCommand: null registry");
    if (entity.IsValid())
    {
        registry->DestroyEntity(entity);
    }
    // TODO: store component data for full undo restoration.
}

void DeleteEntityCommand::Undo()
{
    // Simplified: cannot fully restore a destroyed entity without
    // snapshotting all component data before deletion.
    // TODO: implement component snapshot for proper undo.
}

// ── SpawnMeshEntityCommand ────────────────────────────────────────────────

void SpawnMeshEntityCommand::Execute()
{
    GEN_ASSERT(registry != nullptr, "SpawnMeshEntityCommand: null registry");
    GEN_ASSERT(meshAssetId.IsValid(), "SpawnMeshEntityCommand: invalid mesh AssetID");

    createdEntity = registry->CreateEntity();

    Scene::TransformComponent tx{};
    tx.localPosition = worldPosition;
    tx.localRotation = worldRotation;
    tx.localScale = worldScale;
    tx.parent = ECS::Entity::Invalid();
    tx.dirty = true;
    registry->AddComponent<Scene::TransformComponent>(createdEntity, tx);

    Scene::MeshComponent mesh{};
    mesh.geometryType = Scene::MeshGeometryType::Cube;
    mesh.meshAssetId = meshAssetId;
    mesh.visible = true;
    registry->AddComponent<Scene::MeshComponent>(createdEntity, mesh);

    // Mirror inspector mesh-assignment behavior so dropped mesh assets are
    // immediately ready for skeletal pose evaluation and animation playback UI.
    registry->AddComponent<Scene::SkeletalMeshComponent>(createdEntity);
    registry->AddComponent<Scene::SkeletalPoseComponent>(createdEntity);
    registry->AddComponent<Scene::AnimationPlayerComponent>(createdEntity);

    MaybeAddGeneratedMeshCollider(*registry, createdEntity, meshAssetId, assetDatabase);

    AssignUniqueEntityName(createdEntity, *registry, "Mesh");
}

void SpawnMeshEntityCommand::Undo()
{
    GEN_ASSERT(registry != nullptr, "SpawnMeshEntityCommand: null registry");
    if (createdEntity.IsValid())
    {
        registry->DestroyEntity(createdEntity);
        createdEntity = ECS::Entity::Invalid();
    }
}

// ── Add/Remove MeshComponent ───────────────────────────────────────────────

void AddMeshComponentCommand::Execute()
{
    GEN_ASSERT(registry != nullptr, "AddMeshComponentCommand: null registry");
    if (!registry->IsAlive(entity) || registry->HasComponent<Scene::MeshComponent>(entity))
    {
        return;
    }

    registry->AddComponent<Scene::MeshComponent>(entity, value);
}

void AddMeshComponentCommand::Undo()
{
    GEN_ASSERT(registry != nullptr, "AddMeshComponentCommand: null registry");
    if (!registry->IsAlive(entity) || !registry->HasComponent<Scene::MeshComponent>(entity))
    {
        return;
    }

    registry->RemoveComponent<Scene::MeshComponent>(entity);
}

void RemoveMeshComponentCommand::Execute()
{
    GEN_ASSERT(registry != nullptr, "RemoveMeshComponentCommand: null registry");
    if (!registry->IsAlive(entity) || !registry->HasComponent<Scene::MeshComponent>(entity))
    {
        return;
    }

    if (!hasCapturedValue)
    {
        removedValue = registry->GetComponent<Scene::MeshComponent>(entity);
        hasCapturedValue = true;
    }

    registry->RemoveComponent<Scene::MeshComponent>(entity);
}

void RemoveMeshComponentCommand::Undo()
{
    GEN_ASSERT(registry != nullptr, "RemoveMeshComponentCommand: null registry");
    if (!registry->IsAlive(entity) || registry->HasComponent<Scene::MeshComponent>(entity) || !hasCapturedValue)
    {
        return;
    }

    registry->AddComponent<Scene::MeshComponent>(entity, removedValue);
}

// ── Add/Remove DirectionalLightComponent ───────────────────────────────────

void AddDirectionalLightComponentCommand::Execute()
{
    GEN_ASSERT(registry != nullptr, "AddDirectionalLightComponentCommand: null registry");
    if (!registry->IsAlive(entity) || registry->HasComponent<Scene::DirectionalLightComponent>(entity))
    {
        return;
    }

    registry->AddComponent<Scene::DirectionalLightComponent>(entity, value);
}

void AddDirectionalLightComponentCommand::Undo()
{
    GEN_ASSERT(registry != nullptr, "AddDirectionalLightComponentCommand: null registry");
    if (!registry->IsAlive(entity) || !registry->HasComponent<Scene::DirectionalLightComponent>(entity))
    {
        return;
    }

    registry->RemoveComponent<Scene::DirectionalLightComponent>(entity);
}

void RemoveDirectionalLightComponentCommand::Execute()
{
    GEN_ASSERT(registry != nullptr, "RemoveDirectionalLightComponentCommand: null registry");
    if (!registry->IsAlive(entity) || !registry->HasComponent<Scene::DirectionalLightComponent>(entity))
    {
        return;
    }

    if (!hasCapturedValue)
    {
        removedValue = registry->GetComponent<Scene::DirectionalLightComponent>(entity);
        hasCapturedValue = true;
    }

    registry->RemoveComponent<Scene::DirectionalLightComponent>(entity);
}

void RemoveDirectionalLightComponentCommand::Undo()
{
    GEN_ASSERT(registry != nullptr, "RemoveDirectionalLightComponentCommand: null registry");
    if (!registry->IsAlive(entity)
        || registry->HasComponent<Scene::DirectionalLightComponent>(entity)
        || !hasCapturedValue)
    {
        return;
    }

    registry->AddComponent<Scene::DirectionalLightComponent>(entity, removedValue);
}

// ── Add/Remove PointLightComponent ────────────────────────────────────────

void AddPointLightComponentCommand::Execute()
{
    GEN_ASSERT(registry != nullptr, "AddPointLightComponentCommand: null registry");
    if (!registry->IsAlive(entity) || registry->HasComponent<Scene::PointLightComponent>(entity))
    {
        return;
    }

    registry->AddComponent<Scene::PointLightComponent>(entity, value);
}

void AddPointLightComponentCommand::Undo()
{
    GEN_ASSERT(registry != nullptr, "AddPointLightComponentCommand: null registry");
    if (!registry->IsAlive(entity) || !registry->HasComponent<Scene::PointLightComponent>(entity))
    {
        return;
    }

    registry->RemoveComponent<Scene::PointLightComponent>(entity);
}

void RemovePointLightComponentCommand::Execute()
{
    GEN_ASSERT(registry != nullptr, "RemovePointLightComponentCommand: null registry");
    if (!registry->IsAlive(entity) || !registry->HasComponent<Scene::PointLightComponent>(entity))
    {
        return;
    }

    if (!hasCapturedValue)
    {
        removedValue = registry->GetComponent<Scene::PointLightComponent>(entity);
        hasCapturedValue = true;
    }

    registry->RemoveComponent<Scene::PointLightComponent>(entity);
}

void RemovePointLightComponentCommand::Undo()
{
    GEN_ASSERT(registry != nullptr, "RemovePointLightComponentCommand: null registry");
    if (!registry->IsAlive(entity)
        || registry->HasComponent<Scene::PointLightComponent>(entity)
        || !hasCapturedValue)
    {
        return;
    }

    registry->AddComponent<Scene::PointLightComponent>(entity, removedValue);
}

// ── Add/Remove SpotLightComponent ─────────────────────────────────────────

void AddSpotLightComponentCommand::Execute()
{
    GEN_ASSERT(registry != nullptr, "AddSpotLightComponentCommand: null registry");
    if (!registry->IsAlive(entity) || registry->HasComponent<Scene::SpotLightComponent>(entity))
    {
        return;
    }

    registry->AddComponent<Scene::SpotLightComponent>(entity, value);
}

void AddSpotLightComponentCommand::Undo()
{
    GEN_ASSERT(registry != nullptr, "AddSpotLightComponentCommand: null registry");
    if (!registry->IsAlive(entity) || !registry->HasComponent<Scene::SpotLightComponent>(entity))
    {
        return;
    }

    registry->RemoveComponent<Scene::SpotLightComponent>(entity);
}

void RemoveSpotLightComponentCommand::Execute()
{
    GEN_ASSERT(registry != nullptr, "RemoveSpotLightComponentCommand: null registry");
    if (!registry->IsAlive(entity) || !registry->HasComponent<Scene::SpotLightComponent>(entity))
    {
        return;
    }

    if (!hasCapturedValue)
    {
        removedValue = registry->GetComponent<Scene::SpotLightComponent>(entity);
        hasCapturedValue = true;
    }

    registry->RemoveComponent<Scene::SpotLightComponent>(entity);
}

void RemoveSpotLightComponentCommand::Undo()
{
    GEN_ASSERT(registry != nullptr, "RemoveSpotLightComponentCommand: null registry");
    if (!registry->IsAlive(entity)
        || registry->HasComponent<Scene::SpotLightComponent>(entity)
        || !hasCapturedValue)
    {
        return;
    }

    registry->AddComponent<Scene::SpotLightComponent>(entity, removedValue);
}

// ── Add/Remove SkylightComponent ─────────────────────────────────────────

void AddSkylightComponentCommand::Execute()
{
    GEN_ASSERT(registry != nullptr, "AddSkylightComponentCommand: null registry");
    if (!registry->IsAlive(entity) || registry->HasComponent<Scene::SkylightComponent>(entity))
    {
        return;
    }

    registry->AddComponent<Scene::SkylightComponent>(entity, value);
}

void AddSkylightComponentCommand::Undo()
{
    GEN_ASSERT(registry != nullptr, "AddSkylightComponentCommand: null registry");
    if (!registry->IsAlive(entity) || !registry->HasComponent<Scene::SkylightComponent>(entity))
    {
        return;
    }

    registry->RemoveComponent<Scene::SkylightComponent>(entity);
}

void RemoveSkylightComponentCommand::Execute()
{
    GEN_ASSERT(registry != nullptr, "RemoveSkylightComponentCommand: null registry");
    if (!registry->IsAlive(entity) || !registry->HasComponent<Scene::SkylightComponent>(entity))
    {
        return;
    }

    if (!hasCapturedValue)
    {
        removedValue = registry->GetComponent<Scene::SkylightComponent>(entity);
        hasCapturedValue = true;
    }

    registry->RemoveComponent<Scene::SkylightComponent>(entity);
}

void RemoveSkylightComponentCommand::Undo()
{
    GEN_ASSERT(registry != nullptr, "RemoveSkylightComponentCommand: null registry");
    if (!registry->IsAlive(entity)
        || registry->HasComponent<Scene::SkylightComponent>(entity)
        || !hasCapturedValue)
    {
        return;
    }

    registry->AddComponent<Scene::SkylightComponent>(entity, removedValue);
}

// ── Add/Remove SkyboxComponent ─────────────────────────────────────────

void AddSkyboxComponentCommand::Execute()
{
    GEN_ASSERT(registry != nullptr, "AddSkyboxComponentCommand: null registry");
    if (!registry->IsAlive(entity) || registry->HasComponent<Scene::SkyboxComponent>(entity))
    {
        return;
    }

    registry->AddComponent<Scene::SkyboxComponent>(entity, value);
}

void AddSkyboxComponentCommand::Undo()
{
    GEN_ASSERT(registry != nullptr, "AddSkyboxComponentCommand: null registry");
    if (!registry->IsAlive(entity) || !registry->HasComponent<Scene::SkyboxComponent>(entity))
    {
        return;
    }

    registry->RemoveComponent<Scene::SkyboxComponent>(entity);
}

void RemoveSkyboxComponentCommand::Execute()
{
    GEN_ASSERT(registry != nullptr, "RemoveSkyboxComponentCommand: null registry");
    if (!registry->IsAlive(entity) || !registry->HasComponent<Scene::SkyboxComponent>(entity))
    {
        return;
    }

    if (!hasCapturedValue)
    {
        removedValue = registry->GetComponent<Scene::SkyboxComponent>(entity);
        hasCapturedValue = true;
    }

    registry->RemoveComponent<Scene::SkyboxComponent>(entity);
}

void RemoveSkyboxComponentCommand::Undo()
{
    GEN_ASSERT(registry != nullptr, "RemoveSkyboxComponentCommand: null registry");
    if (!registry->IsAlive(entity)
        || registry->HasComponent<Scene::SkyboxComponent>(entity)
        || !hasCapturedValue)
    {
        return;
    }

    registry->AddComponent<Scene::SkyboxComponent>(entity, removedValue);
}

// ── Add/Remove CameraComponent ─────────────────────────────────────────────

void AddCameraComponentCommand::Execute()
{
    GEN_ASSERT(registry != nullptr, "AddCameraComponentCommand: null registry");
    if (!registry->IsAlive(entity) || registry->HasComponent<Scene::CameraComponent>(entity))
    {
        return;
    }

    registry->AddComponent<Scene::CameraComponent>(entity, value);
}

void AddCameraComponentCommand::Undo()
{
    GEN_ASSERT(registry != nullptr, "AddCameraComponentCommand: null registry");
    if (!registry->IsAlive(entity) || !registry->HasComponent<Scene::CameraComponent>(entity))
    {
        return;
    }

    registry->RemoveComponent<Scene::CameraComponent>(entity);
}

void RemoveCameraComponentCommand::Execute()
{
    GEN_ASSERT(registry != nullptr, "RemoveCameraComponentCommand: null registry");
    if (!registry->IsAlive(entity) || !registry->HasComponent<Scene::CameraComponent>(entity))
    {
        return;
    }

    if (!hasCapturedValue)
    {
        removedValue = registry->GetComponent<Scene::CameraComponent>(entity);
        hasCapturedValue = true;
    }

    registry->RemoveComponent<Scene::CameraComponent>(entity);
}

void RemoveCameraComponentCommand::Undo()
{
    GEN_ASSERT(registry != nullptr, "RemoveCameraComponentCommand: null registry");
    if (!registry->IsAlive(entity) || registry->HasComponent<Scene::CameraComponent>(entity) || !hasCapturedValue)
    {
        return;
    }

    registry->AddComponent<Scene::CameraComponent>(entity, removedValue);
}

// ── Add/Remove MaterialComponent ───────────────────────────────────────────

void AddMaterialComponentCommand::Execute()
{
    GEN_ASSERT(registry != nullptr, "AddMaterialComponentCommand: null registry");
    if (!registry->IsAlive(entity) || registry->HasComponent<Scene::MaterialComponent>(entity))
    {
        return;
    }

    registry->AddComponent<Scene::MaterialComponent>(entity, value);
}

void AddMaterialComponentCommand::Undo()
{
    GEN_ASSERT(registry != nullptr, "AddMaterialComponentCommand: null registry");
    if (!registry->IsAlive(entity) || !registry->HasComponent<Scene::MaterialComponent>(entity))
    {
        return;
    }

    registry->RemoveComponent<Scene::MaterialComponent>(entity);
}

void RemoveMaterialComponentCommand::Execute()
{
    GEN_ASSERT(registry != nullptr, "RemoveMaterialComponentCommand: null registry");
    if (!registry->IsAlive(entity) || !registry->HasComponent<Scene::MaterialComponent>(entity))
    {
        return;
    }

    if (!hasCapturedValue)
    {
        removedValue = registry->GetComponent<Scene::MaterialComponent>(entity);
        hasCapturedValue = true;
    }

    registry->RemoveComponent<Scene::MaterialComponent>(entity);
}

void RemoveMaterialComponentCommand::Undo()
{
    GEN_ASSERT(registry != nullptr, "RemoveMaterialComponentCommand: null registry");
    if (!registry->IsAlive(entity) || registry->HasComponent<Scene::MaterialComponent>(entity) || !hasCapturedValue)
    {
        return;
    }

    registry->AddComponent<Scene::MaterialComponent>(entity, removedValue);
}

} // namespace Genesis::Editor
