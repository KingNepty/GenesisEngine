# ============================================================================
# Genesis::Scene — Scene Management
# ============================================================================
# World, transform hierarchy, prefabs, scene serialization.
# Dependency: Genesis::Core, Genesis::ECS, Genesis::Asset
# ============================================================================

genesis_add_module(
    NAME Scene
    PCH Private/ScenePch.h
    SOURCES
        Private/NodeGraph.cpp
        Private/FlowScriptGraph.cpp
        Private/FlowScriptGraphIO.cpp
        Private/AnimatorSource.cpp
        Private/AnimatorSystem.cpp
        Private/AnimationSystem.cpp
        Private/TerrainMeshGenerator.cpp
        Private/TerrainPaint.cpp
        Private/TerrainFoliage.cpp
        Private/TerrainHeightmap.cpp
        Private/TerrainEditing.cpp
        Private/TerrainInteraction.cpp
        Private/TerrainSharedIndexBufferCache.cpp
        Private/TerrainSystem.cpp
        Private/LodSelection.cpp
        Private/SkeletalAnimationBinding.cpp
        Private/Camera.cpp
        Private/CameraSystem.cpp
        Private/MaterialSource.cpp
        Private/World.cpp
        Private/TransformSystem.cpp
        Private/Prefab.cpp
        Private/SceneSerializer.cpp
        Private/SceneManager.cpp
    HEADERS
        Include/Genesis/Scene/NodeGraph.h
        Include/Genesis/Scene/FlowScriptGraph.h
        Include/Genesis/Scene/FlowScriptGraphIO.h
        Include/Genesis/Scene/VisualScriptComponent.h
        Include/Genesis/Scene/AnimatorSource.h
        Include/Genesis/Scene/ActiveComponent.h
        Include/Genesis/Scene/AnimatorSystem.h
        Include/Genesis/Scene/AnimationSystem.h
        Include/Genesis/Scene/SkeletalAnimationBinding.h
        Include/Genesis/Scene/Camera.h
        Include/Genesis/Scene/CameraComponent.h
        Include/Genesis/Scene/CameraSystem.h
        Include/Genesis/Scene/TerrainMeshGenerator.h
        Include/Genesis/Scene/TerrainHeightmap.h
        Include/Genesis/Scene/TerrainEditing.h
        Include/Genesis/Scene/TerrainInteraction.h
        Include/Genesis/Scene/TerrainSharedIndexBufferCache.h
        Include/Genesis/Scene/TerrainSystem.h
        Include/Genesis/Scene/LodSelection.h
        Include/Genesis/Scene/SkeletalAnimationComponent.h
        Include/Genesis/Scene/World.h
        Include/Genesis/Scene/TransformSystem.h
        Include/Genesis/Scene/MeshComponent.h
        Include/Genesis/Scene/MaterialComponent.h
        Include/Genesis/Scene/ParticleSystemComponent.h
        Include/Genesis/Scene/MaterialSource.h
        Include/Genesis/Scene/RenderSettingsComponent.h
        Include/Genesis/Scene/PostProcessSettingsComponent.h
        Include/Genesis/Scene/LightComponent.h
        Include/Genesis/Scene/Prefab.h
        Include/Genesis/Scene/SceneSerializer.h
        Include/Genesis/Scene/SceneManager.h
        Private/ScenePch.h
    PUBLIC_DEPS
        Genesis::Core
        Genesis::ECS
    PRIVATE_DEPS
        Genesis::Asset
        Genesis::Gameplay
        Genesis::JobSystem
        Genesis::Physics
        stb_headers
)
