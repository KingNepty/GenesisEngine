/// @file UndoRedo.cpp
/// @brief Command-pattern undo/redo system implementation.

#include <Genesis/Editor/UndoRedo.h>
#include <Genesis/Editor/SubMeshProxy.h>
#include <Genesis/Editor/EntityNaming.h>
#include <Genesis/Asset/AssetDatabase.h>
#include <Genesis/Asset/GenaReader.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/Gameplay/GameplayComponents.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Scene/MeshComponent.h>
#include <Genesis/Scene/SkeletalAnimationComponent.h>
#include <Genesis/Scene/NameComponent.h>
#include <Genesis/Scene/ParticleSystemComponent.h>
#include <Genesis/Scene/RenderSettingsComponent.h>
#include <Genesis/Scene/PostProcessSettingsComponent.h>
#include <Genesis/Scene/TerrainComponent.h>
#include <Genesis/Scene/VisualScriptComponent.h>
#include <Genesis/Physics/PhysicsComponents.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Log/Log.h>

#include <fstream>
#include <filesystem>
#include <cmath>
#include <vector>

namespace Genesis::Editor
{

struct DeleteEntitySnapshot
{
    bool hasTransform = false;
    Scene::TransformComponent transform{};

    bool hasMesh = false;
    Scene::MeshComponent mesh{};

    bool hasSkeletalMesh = false;
    Scene::SkeletalMeshComponent skeletalMesh{};

    bool hasAnimationPlayer = false;
    Scene::AnimationPlayerComponent animationPlayer{};

    bool hasSkeletalPose = false;
    Scene::SkeletalPoseComponent skeletalPose{};

    bool hasMaterial = false;
    Scene::MaterialComponent material{};

    bool hasName = false;
    Scene::NameComponent name{};

    bool hasCamera = false;
    Scene::CameraComponent camera{};

    bool hasDirectionalLight = false;
    Scene::DirectionalLightComponent directionalLight{};

    bool hasSkylight = false;
    Scene::SkylightComponent skylight{};

    bool hasSkybox = false;
    Scene::SkyboxComponent skybox{};

    bool hasPointLight = false;
    Scene::PointLightComponent pointLight{};

    bool hasSpotLight = false;
    Scene::SpotLightComponent spotLight{};

    bool hasParticleSystem = false;
    Scene::ParticleSystemComponent particleSystem{};

    bool hasRenderSettings = false;
    Scene::RenderSettingsComponent renderSettings{};

    bool hasPostProcessSettings = false;
    Scene::PostProcessSettingsComponent postProcessSettings{};

    bool hasCollider = false;
    Physics::ColliderComponent collider{};

    bool hasPhysicsBody = false;
    Physics::PhysicsBodyComponent physicsBody{};

    bool hasCharacterController = false;
    Gameplay::CharacterControllerComponent characterController{};

    bool hasCameraFollow = false;
    Gameplay::CameraFollowComponent cameraFollow{};

    bool hasOrbitCamera = false;
    Gameplay::OrbitCameraComponent orbitCamera{};

    bool hasHealth = false;
    Gameplay::HealthComponent health{};

    bool hasTeam = false;
    Gameplay::TeamComponent team{};

    bool hasInteractable = false;
    Gameplay::InteractableComponent interactable{};

    bool hasDamageOnContact = false;
    Gameplay::DamageOnContactComponent damageOnContact{};

    bool hasLifetime = false;
    Gameplay::LifetimeComponent lifetime{};

    bool hasGameplayTags = false;
    Gameplay::GameplayTagSetComponent gameplayTags{};

    bool hasAbility = false;
    Gameplay::AbilityComponent ability{};

    bool hasScript = false;
    Gameplay::ScriptComponent script{};

    bool hasVisualScript = false;
    Scene::VisualScriptComponent visualScript{};
};

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Editor;

static void SanitizeScriptRuntimeRefs(Gameplay::ScriptComponent& script)
{
    for (auto& scriptSlot : script.scripts)
    {
        scriptSlot.chunkRef = Gameplay::ScriptComponent::kLuaNoRef;
        scriptSlot.onCreateRef = Gameplay::ScriptComponent::kLuaNoRef;
        scriptSlot.onUpdateRef = Gameplay::ScriptComponent::kLuaNoRef;
        scriptSlot.onEventRef = Gameplay::ScriptComponent::kLuaNoRef;
        scriptSlot.stateRef = Gameplay::ScriptComponent::kLuaNoRef;
        scriptSlot.loaded = false;
        scriptSlot.createdCalled = false;
        scriptSlot.lastWriteTimeToken = 0;
    }
}

static void CaptureDeleteEntitySnapshot(ECS::Registry& registry,
                                        ECS::Entity entity,
                                        DeleteEntitySnapshot& outSnapshot)
{
    outSnapshot = DeleteEntitySnapshot{};

    if (const auto* comp = registry.TryGetComponent<Scene::TransformComponent>(entity))
    {
        outSnapshot.hasTransform = true;
        outSnapshot.transform = *comp;
    }
    if (const auto* comp = registry.TryGetComponent<Scene::MeshComponent>(entity))
    {
        outSnapshot.hasMesh = true;
        outSnapshot.mesh = *comp;
    }
    if (const auto* comp = registry.TryGetComponent<Scene::SkeletalMeshComponent>(entity))
    {
        outSnapshot.hasSkeletalMesh = true;
        outSnapshot.skeletalMesh = *comp;
    }
    if (const auto* comp = registry.TryGetComponent<Scene::AnimationPlayerComponent>(entity))
    {
        outSnapshot.hasAnimationPlayer = true;
        outSnapshot.animationPlayer = *comp;
    }
    if (const auto* comp = registry.TryGetComponent<Scene::SkeletalPoseComponent>(entity))
    {
        outSnapshot.hasSkeletalPose = true;
        outSnapshot.skeletalPose = *comp;
    }
    if (const auto* comp = registry.TryGetComponent<Scene::MaterialComponent>(entity))
    {
        outSnapshot.hasMaterial = true;
        outSnapshot.material = *comp;
    }
    if (const auto* comp = registry.TryGetComponent<Scene::NameComponent>(entity))
    {
        outSnapshot.hasName = true;
        outSnapshot.name = *comp;
    }
    if (const auto* comp = registry.TryGetComponent<Scene::CameraComponent>(entity))
    {
        outSnapshot.hasCamera = true;
        outSnapshot.camera = *comp;
    }
    if (const auto* comp = registry.TryGetComponent<Scene::DirectionalLightComponent>(entity))
    {
        outSnapshot.hasDirectionalLight = true;
        outSnapshot.directionalLight = *comp;
    }
    if (const auto* comp = registry.TryGetComponent<Scene::SkylightComponent>(entity))
    {
        outSnapshot.hasSkylight = true;
        outSnapshot.skylight = *comp;
    }
    if (const auto* comp = registry.TryGetComponent<Scene::SkyboxComponent>(entity))
    {
        outSnapshot.hasSkybox = true;
        outSnapshot.skybox = *comp;
    }
    if (const auto* comp = registry.TryGetComponent<Scene::PointLightComponent>(entity))
    {
        outSnapshot.hasPointLight = true;
        outSnapshot.pointLight = *comp;
    }
    if (const auto* comp = registry.TryGetComponent<Scene::SpotLightComponent>(entity))
    {
        outSnapshot.hasSpotLight = true;
        outSnapshot.spotLight = *comp;
    }
    if (const auto* comp = registry.TryGetComponent<Scene::ParticleSystemComponent>(entity))
    {
        outSnapshot.hasParticleSystem = true;
        outSnapshot.particleSystem = *comp;
    }
    if (const auto* comp = registry.TryGetComponent<Scene::RenderSettingsComponent>(entity))
    {
        outSnapshot.hasRenderSettings = true;
        outSnapshot.renderSettings = *comp;
    }
    if (const auto* comp = registry.TryGetComponent<Scene::PostProcessSettingsComponent>(entity))
    {
        outSnapshot.hasPostProcessSettings = true;
        outSnapshot.postProcessSettings = *comp;
    }
    if (const auto* comp = registry.TryGetComponent<Physics::ColliderComponent>(entity))
    {
        outSnapshot.hasCollider = true;
        outSnapshot.collider = *comp;
    }
    if (const auto* comp = registry.TryGetComponent<Physics::PhysicsBodyComponent>(entity))
    {
        outSnapshot.hasPhysicsBody = true;
        outSnapshot.physicsBody = *comp;
    }
    if (const auto* comp = registry.TryGetComponent<Gameplay::CharacterControllerComponent>(entity))
    {
        outSnapshot.hasCharacterController = true;
        outSnapshot.characterController = *comp;
    }
    if (const auto* comp = registry.TryGetComponent<Gameplay::CameraFollowComponent>(entity))
    {
        outSnapshot.hasCameraFollow = true;
        outSnapshot.cameraFollow = *comp;
    }
    if (const auto* comp = registry.TryGetComponent<Gameplay::OrbitCameraComponent>(entity))
    {
        outSnapshot.hasOrbitCamera = true;
        outSnapshot.orbitCamera = *comp;
    }
    if (const auto* comp = registry.TryGetComponent<Gameplay::HealthComponent>(entity))
    {
        outSnapshot.hasHealth = true;
        outSnapshot.health = *comp;
    }
    if (const auto* comp = registry.TryGetComponent<Gameplay::TeamComponent>(entity))
    {
        outSnapshot.hasTeam = true;
        outSnapshot.team = *comp;
    }
    if (const auto* comp = registry.TryGetComponent<Gameplay::InteractableComponent>(entity))
    {
        outSnapshot.hasInteractable = true;
        outSnapshot.interactable = *comp;
    }
    if (const auto* comp = registry.TryGetComponent<Gameplay::DamageOnContactComponent>(entity))
    {
        outSnapshot.hasDamageOnContact = true;
        outSnapshot.damageOnContact = *comp;
    }
    if (const auto* comp = registry.TryGetComponent<Gameplay::LifetimeComponent>(entity))
    {
        outSnapshot.hasLifetime = true;
        outSnapshot.lifetime = *comp;
    }
    if (const auto* comp = registry.TryGetComponent<Gameplay::GameplayTagSetComponent>(entity))
    {
        outSnapshot.hasGameplayTags = true;
        outSnapshot.gameplayTags = *comp;
    }
    if (const auto* comp = registry.TryGetComponent<Gameplay::AbilityComponent>(entity))
    {
        outSnapshot.hasAbility = true;
        outSnapshot.ability = *comp;
    }

    if (const auto* script = registry.TryGetComponent<Gameplay::ScriptComponent>(entity))
    {
        outSnapshot.hasScript = true;
        outSnapshot.script = *script;
        SanitizeScriptRuntimeRefs(outSnapshot.script);
    }

    if (const auto* visualScript = registry.TryGetComponent<Scene::VisualScriptComponent>(entity))
    {
        outSnapshot.hasVisualScript = true;
        outSnapshot.visualScript = *visualScript;
        outSnapshot.visualScript.graph = Scene::FlowScriptGraph{};
    }
}

[[nodiscard]] static ECS::Entity RestoreDeleteEntitySnapshot(ECS::Registry& registry,
                                                             const DeleteEntitySnapshot& snapshot)
{
    const ECS::Entity restored = registry.CreateEntity();

    if (snapshot.hasTransform)
    {
        Scene::TransformComponent transform = snapshot.transform;
        if (transform.parent.IsValid() && !registry.IsAlive(transform.parent))
        {
            transform.parent = ECS::Entity::Invalid();
        }
        transform.dirty = true;
        registry.AddComponent<Scene::TransformComponent>(restored, transform);
    }

    if (snapshot.hasMesh)
    {
        registry.AddComponent<Scene::MeshComponent>(restored, snapshot.mesh);
    }
    if (snapshot.hasSkeletalMesh)
    {
        registry.AddComponent<Scene::SkeletalMeshComponent>(restored, snapshot.skeletalMesh);
    }
    if (snapshot.hasAnimationPlayer)
    {
        registry.AddComponent<Scene::AnimationPlayerComponent>(restored, snapshot.animationPlayer);
    }
    if (snapshot.hasSkeletalPose)
    {
        registry.AddComponent<Scene::SkeletalPoseComponent>(restored, snapshot.skeletalPose);
    }
    if (snapshot.hasMaterial)
    {
        registry.AddComponent<Scene::MaterialComponent>(restored, snapshot.material);
    }
    if (snapshot.hasName)
    {
        registry.AddComponent<Scene::NameComponent>(restored, snapshot.name);
    }
    if (snapshot.hasCamera)
    {
        registry.AddComponent<Scene::CameraComponent>(restored, snapshot.camera);
    }
    if (snapshot.hasDirectionalLight)
    {
        registry.AddComponent<Scene::DirectionalLightComponent>(restored, snapshot.directionalLight);
    }
    if (snapshot.hasSkylight)
    {
        registry.AddComponent<Scene::SkylightComponent>(restored, snapshot.skylight);
    }
    if (snapshot.hasSkybox)
    {
        registry.AddComponent<Scene::SkyboxComponent>(restored, snapshot.skybox);
    }
    if (snapshot.hasPointLight)
    {
        registry.AddComponent<Scene::PointLightComponent>(restored, snapshot.pointLight);
    }
    if (snapshot.hasSpotLight)
    {
        registry.AddComponent<Scene::SpotLightComponent>(restored, snapshot.spotLight);
    }
    if (snapshot.hasParticleSystem)
    {
        registry.AddComponent<Scene::ParticleSystemComponent>(restored, snapshot.particleSystem);
    }
    if (snapshot.hasRenderSettings)
    {
        registry.AddComponent<Scene::RenderSettingsComponent>(restored, snapshot.renderSettings);
    }
    if (snapshot.hasPostProcessSettings)
    {
        registry.AddComponent<Scene::PostProcessSettingsComponent>(restored, snapshot.postProcessSettings);
    }
    if (snapshot.hasCollider)
    {
        registry.AddComponent<Physics::ColliderComponent>(restored, snapshot.collider);
    }
    if (snapshot.hasPhysicsBody)
    {
        registry.AddComponent<Physics::PhysicsBodyComponent>(restored, snapshot.physicsBody);
    }
    if (snapshot.hasCharacterController)
    {
        registry.AddComponent<Gameplay::CharacterControllerComponent>(restored, snapshot.characterController);
    }
    if (snapshot.hasCameraFollow)
    {
        registry.AddComponent<Gameplay::CameraFollowComponent>(restored, snapshot.cameraFollow);
    }
    if (snapshot.hasOrbitCamera)
    {
        registry.AddComponent<Gameplay::OrbitCameraComponent>(restored, snapshot.orbitCamera);
    }
    if (snapshot.hasHealth)
    {
        registry.AddComponent<Gameplay::HealthComponent>(restored, snapshot.health);
    }
    if (snapshot.hasTeam)
    {
        registry.AddComponent<Gameplay::TeamComponent>(restored, snapshot.team);
    }
    if (snapshot.hasInteractable)
    {
        registry.AddComponent<Gameplay::InteractableComponent>(restored, snapshot.interactable);
    }
    if (snapshot.hasDamageOnContact)
    {
        registry.AddComponent<Gameplay::DamageOnContactComponent>(restored, snapshot.damageOnContact);
    }
    if (snapshot.hasLifetime)
    {
        registry.AddComponent<Gameplay::LifetimeComponent>(restored, snapshot.lifetime);
    }
    if (snapshot.hasGameplayTags)
    {
        registry.AddComponent<Gameplay::GameplayTagSetComponent>(restored, snapshot.gameplayTags);
    }
    if (snapshot.hasAbility)
    {
        registry.AddComponent<Gameplay::AbilityComponent>(restored, snapshot.ability);
    }

    if (snapshot.hasScript)
    {
        Gameplay::ScriptComponent scriptCopy = snapshot.script;
        SanitizeScriptRuntimeRefs(scriptCopy);
        registry.AddComponent<Gameplay::ScriptComponent>(restored, scriptCopy);
    }

    if (snapshot.hasVisualScript)
    {
        Scene::VisualScriptComponent visualScriptCopy = snapshot.visualScript;
        visualScriptCopy.graph = Scene::FlowScriptGraph{};
        registry.AddComponent<Scene::VisualScriptComponent>(restored, visualScriptCopy);
    }

    return restored;
}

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

DeleteEntityCommand::~DeleteEntityCommand()
{
    delete snapshot;
    snapshot = nullptr;
}

void DeleteEntityCommand::Execute()
{
    GEN_ASSERT(registry != nullptr, "DeleteEntityCommand: null registry");
    if (!entity.IsValid())
    {
        return;
    }

    if (snapshot == nullptr)
    {
        if (!registry->IsAlive(entity))
        {
            return;
        }

        snapshot = new DeleteEntitySnapshot();
        CaptureDeleteEntitySnapshot(*registry, entity, *snapshot);
    }

    if (registry->IsAlive(entity))
    {
        registry->DestroyEntity(entity);
    }
}

void DeleteEntityCommand::Undo()
{
    GEN_ASSERT(registry != nullptr, "DeleteEntityCommand: null registry");
    if (snapshot == nullptr)
    {
        return;
    }

    entity = RestoreDeleteEntitySnapshot(*registry, *snapshot);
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

// ── TerrainHeightEditCommand ──────────────────────────────────────────────

namespace
{

static bool CanMutateTerrainHeightEdit(const TerrainHeightEditCommand& command)
{
    if (command.registry == nullptr
        || !command.terrainEntity.IsValid()
        || !command.registry->IsAlive(command.terrainEntity)
        || command.indices.empty()
        || command.beforeHeights.size() != command.indices.size()
        || command.afterHeights.size() != command.indices.size())
    {
        return false;
    }

    return command.registry->TryGetComponent<Scene::TerrainComponent>(command.terrainEntity) != nullptr;
}

static void ApplyTerrainHeightEdit(const TerrainHeightEditCommand& command,
                                   const std::vector<f32>& heights)
{
    if (!CanMutateTerrainHeightEdit(command))
    {
        return;
    }

    Scene::TerrainComponent& terrain = command.registry->GetComponent<Scene::TerrainComponent>(command.terrainEntity);
    const usize sampleCount = terrain.heightData.size();
    bool appliedAny = false;
    for (usize i = 0; i < command.indices.size(); ++i)
    {
        const usize sampleIndex = static_cast<usize>(command.indices[i]);
        if (sampleIndex >= sampleCount)
        {
            continue;
        }

        terrain.heightData[sampleIndex] = heights[i];
        appliedAny = true;
    }

    if (appliedAny)
    {
        Scene::MarkChunksDirty(terrain, command.minX, command.minZ, command.maxX, command.maxZ);
    }
}

} // namespace

void TerrainHeightEditCommand::Execute()
{
    ApplyTerrainHeightEdit(*this, afterHeights);
}

void TerrainHeightEditCommand::Undo()
{
    ApplyTerrainHeightEdit(*this, beforeHeights);
}

// ── TerrainPaintEditCommand ─────────────────────────────────────────────

namespace
{

[[nodiscard]] bool TerrainWeightPixelsDiffer(const glm::vec4& lhs, const glm::vec4& rhs)
{
    constexpr f32 kWeightEpsilon = 1e-6f;
    return std::fabs(lhs.x - rhs.x) > kWeightEpsilon
        || std::fabs(lhs.y - rhs.y) > kWeightEpsilon
        || std::fabs(lhs.z - rhs.z) > kWeightEpsilon
        || std::fabs(lhs.w - rhs.w) > kWeightEpsilon;
}

[[nodiscard]] bool CanMutateTerrainPaintEdit(const TerrainPaintEditCommand& command)
{
    if (command.registry == nullptr
        || !command.terrainEntity.IsValid()
        || !command.registry->IsAlive(command.terrainEntity)
        || command.pixelIndices.empty()
        || command.beforeWeights.size() != command.pixelIndices.size()
        || command.afterWeights.size() != command.pixelIndices.size())
    {
        return false;
    }

    const Scene::TerrainComponent* terrain = command.registry->TryGetComponent<Scene::TerrainComponent>(command.terrainEntity);
    if (terrain == nullptr || terrain->weightmaps.empty())
    {
        return false;
    }

    const Scene::TerrainWeightmap& weightmap = terrain->weightmaps[0];
    return weightmap.resolution > 0u && !weightmap.weights.empty();
}

void ApplyTerrainPaintEdit(const TerrainPaintEditCommand& command, const std::vector<glm::vec4>& weights)
{
    if (!CanMutateTerrainPaintEdit(command))
    {
        return;
    }

    Scene::TerrainComponent& terrain = command.registry->GetComponent<Scene::TerrainComponent>(command.terrainEntity);
    if (terrain.weightmaps.empty())
    {
        return;
    }

    Scene::TerrainWeightmap& weightmap = terrain.weightmaps[0];
    const u32 resolution = weightmap.resolution;
    if (resolution == 0u || weightmap.weights.empty())
    {
        return;
    }

    bool appliedAny = false;
    u32 minX = resolution - 1u;
    u32 minZ = resolution - 1u;
    u32 maxX = 0u;
    u32 maxZ = 0u;

    for (usize i = 0; i < command.pixelIndices.size(); ++i)
    {
        const u32 pixelIndex = command.pixelIndices[i];
        const usize sampleIndex = static_cast<usize>(pixelIndex);
        if (sampleIndex >= weightmap.weights.size())
        {
            continue;
        }

        if (!TerrainWeightPixelsDiffer(weightmap.weights[sampleIndex], weights[i]))
        {
            continue;
        }

        weightmap.weights[sampleIndex] = weights[i];
        const u32 sampleX = pixelIndex % resolution;
        const u32 sampleZ = pixelIndex / resolution;
        minX = std::min(minX, sampleX);
        minZ = std::min(minZ, sampleZ);
        maxX = std::max(maxX, sampleX);
        maxZ = std::max(maxZ, sampleZ);
        appliedAny = true;
    }

    if (appliedAny)
    {
        Scene::MarkWeightmapRegionDirty(weightmap, minX, minZ, maxX, maxZ);
    }
}

[[nodiscard]] bool FoliageFloatNear(f32 lhs, f32 rhs)
{
    constexpr f32 kFoliageEpsilon = 1e-4f;
    return std::fabs(lhs - rhs) <= kFoliageEpsilon;
}

[[nodiscard]] bool FoliageVec3Near(const glm::vec3& lhs, const glm::vec3& rhs)
{
    return FoliageFloatNear(lhs.x, rhs.x)
        && FoliageFloatNear(lhs.y, rhs.y)
        && FoliageFloatNear(lhs.z, rhs.z);
}

[[nodiscard]] bool FoliageQuatNear(const glm::quat& lhs, const glm::quat& rhs)
{
    return FoliageFloatNear(lhs.x, rhs.x)
        && FoliageFloatNear(lhs.y, rhs.y)
        && FoliageFloatNear(lhs.z, rhs.z)
        && FoliageFloatNear(lhs.w, rhs.w);
}

[[nodiscard]] bool FoliageIdentityMatches(const Scene::FoliageInstance& lhs, const Scene::FoliageInstance& rhs)
{
    if (lhs.id != 0 && rhs.id != 0)
    {
        return lhs.id == rhs.id;
    }

    return lhs.foliageTypeIndex == rhs.foliageTypeIndex
        && FoliageVec3Near(lhs.position, rhs.position)
        && FoliageQuatNear(lhs.rotation, rhs.rotation)
        && FoliageVec3Near(lhs.scale, rhs.scale)
        && lhs.sourceSurface == rhs.sourceSurface
        && lhs.sourceSurfaceType == rhs.sourceSurfaceType;
}

void EnsureFoliageCounterIncludes(Scene::TerrainFoliageComponent& foliage, const Scene::FoliageInstance& instance)
{
    if (instance.id == 0)
    {
        return;
    }

    if (foliage.nextInstanceId <= instance.id)
    {
        foliage.nextInstanceId = instance.id + 1;
        if (foliage.nextInstanceId == 0)
        {
            foliage.nextInstanceId = 1;
        }
    }
}

[[nodiscard]] bool ContainsFoliageInstance(const Scene::TerrainFoliageComponent& foliage,
                                           const Scene::FoliageInstance& target)
{
    for (const Scene::FoliageInstance& instance : foliage.instances)
    {
        if (FoliageIdentityMatches(instance, target))
        {
            return true;
        }
    }

    return false;
}

void AddFoliageInstances(Scene::TerrainComponent& terrain, const std::vector<Scene::FoliageInstance>& instances)
{
    Scene::TerrainFoliageComponent& foliage = terrain.foliage;
    for (const Scene::FoliageInstance& instance : instances)
    {
        if (ContainsFoliageInstance(foliage, instance))
        {
            EnsureFoliageCounterIncludes(foliage, instance);
            continue;
        }

        static_cast<void>(Scene::AddFoliageInstance(terrain, instance));
    }
}

[[nodiscard]] bool RemoveOneFoliageInstance(Scene::TerrainFoliageComponent& foliage,
                                            const Scene::FoliageInstance& target)
{
    for (auto it = foliage.instances.begin(); it != foliage.instances.end(); ++it)
    {
        if (FoliageIdentityMatches(*it, target))
        {
            foliage.instances.erase(it);
            return true;
        }
    }

    return false;
}

void RemoveFoliageInstances(Scene::TerrainFoliageComponent& foliage, const std::vector<Scene::FoliageInstance>& instances)
{
    for (const Scene::FoliageInstance& instance : instances)
    {
        static_cast<void>(RemoveOneFoliageInstance(foliage, instance));
    }
}

[[nodiscard]] bool CanMutateFoliageEdit(const FoliageEditCommand& command)
{
    if (command.registry == nullptr
        || !command.terrainEntity.IsValid()
        || !command.registry->IsAlive(command.terrainEntity))
    {
        return false;
    }

    return command.registry->TryGetComponent<Scene::TerrainComponent>(command.terrainEntity) != nullptr;
}

} // namespace

void TerrainPaintEditCommand::Execute()
{
    ApplyTerrainPaintEdit(*this, afterWeights);
}

void TerrainPaintEditCommand::Undo()
{
    ApplyTerrainPaintEdit(*this, beforeWeights);
}

void FoliageEditCommand::Execute()
{
    if (!CanMutateFoliageEdit(*this))
    {
        return;
    }

    Scene::TerrainComponent& terrain = registry->GetComponent<Scene::TerrainComponent>(terrainEntity);
    const usize beforeCount = terrain.foliage.instances.size();

    AddFoliageInstances(terrain, addedInstances);
    RemoveFoliageInstances(terrain.foliage, removedInstances);

    if (terrain.foliage.instances.size() != beforeCount)
    {
        terrain.foliage.dirty = true;
        terrain.foliage.dirtyAllBatches = true;
        terrain.foliage.cellsDirty = true;
    }
}

void FoliageEditCommand::Undo()
{
    if (!CanMutateFoliageEdit(*this))
    {
        return;
    }

    Scene::TerrainComponent& terrain = registry->GetComponent<Scene::TerrainComponent>(terrainEntity);
    const usize beforeCount = terrain.foliage.instances.size();

    RemoveFoliageInstances(terrain.foliage, addedInstances);
    AddFoliageInstances(terrain, removedInstances);

    if (terrain.foliage.instances.size() != beforeCount)
    {
        terrain.foliage.dirty = true;
        terrain.foliage.dirtyAllBatches = true;
        terrain.foliage.cellsDirty = true;
    }
}

} // namespace Genesis::Editor
