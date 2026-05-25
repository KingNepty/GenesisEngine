# Genesis Engine — Feature Locations

This document maps every major engine feature to its source files. All paths are relative to the repository root.

---

## Engine

### Asset System
| Feature | Header | Source |
|---------|--------|--------|
| Asset ID | `Engine/Asset/Include/Genesis/Asset/AssetID.h` | `Engine/Asset/Private/AssetID.cpp` |
| Asset Descriptor (`.genasset` sidecar per source asset) | `Engine/Asset/Include/Genesis/Asset/AssetDescriptor.h` | `Engine/Asset/Private/AssetDescriptor.cpp` |
| Asset Database (project catalog, `Library/AssetDB.bin` persistence) | `Engine/Asset/Include/Genesis/Asset/AssetDatabase.h` | `Engine/Asset/Private/AssetDatabase.cpp` |
| Asset Handle | `Engine/Asset/Include/Genesis/Asset/AssetHandle.h` | — |
| Asset Importer (source reimport + extracted artifact registration + skeleton dependency tagging) | `Engine/Asset/Include/Genesis/Asset/AssetImporter.h` | `Engine/Asset/Private/AssetImporter.cpp` |
| Animator Source Asset Type (`.ganimator`, source-only descriptor registration + logical Animator classification) | `Engine/Asset/Include/Genesis/Asset/GenaFormat.h` | `Engine/Asset/Private/AssetImporter.cpp` / `Editor/Private/Panels/AssetBrowserPanel.cpp` |
| Asset Loader | `Engine/Asset/Include/Genesis/Asset/AssetLoader.h` | `Engine/Asset/Private/AssetLoader.cpp` |
| Asset Registry | `Engine/Asset/Include/Genesis/Asset/AssetRegistry.h` | `Engine/Asset/Private/AssetRegistry.cpp` |
| GENA Format Definition | `Engine/Asset/Include/Genesis/Asset/GenaFormat.h` | — |
| GENA Reader (mesh/texture/animation/skeleton parsing) | `Engine/Asset/Include/Genesis/Asset/GenaReader.h` | `Engine/Asset/Private/GenaReader.cpp` |
| Mesh SubMesh Bounds Metadata (legacy + extended table compatibility) | `Engine/Asset/Include/Genesis/Asset/GenaFormat.h` / `GenaReader.h` | `Engine/Asset/Private/GenaReader.cpp` |
| Mesh SubMesh Authored Name Metadata (named extended submesh table) | `Engine/Asset/Include/Genesis/Asset/GenaFormat.h` / `GenaReader.h` | `Engine/Asset/Private/GenaReader.cpp` |
| Import Settings | `Engine/Asset/Include/Genesis/Asset/ImportSettings.h` | — |
| Import Settings Persistence (sidecar mesh extraction + collision generation flags) | `Engine/Asset/Include/Genesis/Asset/ImportSettings.h` | `Engine/Asset/Private/AssetDescriptor.cpp` |
| Mesh Primitives | `Engine/Asset/Include/Genesis/Asset/MeshPrimitives.h` | `Engine/Asset/Private/MeshPrimitives.cpp` |

---

### Core
#### Containers
| Feature | Header |
|---------|--------|
| Dynamic Array | `Engine/Core/Include/Genesis/Core/Containers/Array.h` |
| Fixed-Size Array | `Engine/Core/Include/Genesis/Core/Containers/FixedArray.h` |
| Hash Utilities | `Engine/Core/Include/Genesis/Core/Containers/Hash.h` |
| Hash Map | `Engine/Core/Include/Genesis/Core/Containers/HashMap.h` |
| Ring Buffer | `Engine/Core/Include/Genesis/Core/Containers/RingBuffer.h` |
| Span | `Engine/Core/Include/Genesis/Core/Containers/Span.h` |
| Sparse Set | `Engine/Core/Include/Genesis/Core/Containers/SparseSet.h` |

#### Math
| Feature | Header |
|---------|--------|
| AABB | `Engine/Core/Include/Genesis/Core/Math/AABB.h` |
| Frustum | `Engine/Core/Include/Genesis/Core/Math/Frustum.h` |
| GLM Config | `Engine/Core/Include/Genesis/Core/Math/GlmConfig.h` |
| Mat4x4 | `Engine/Core/Include/Genesis/Core/Math/Mat4x4.h` |
| Math Common | `Engine/Core/Include/Genesis/Core/Math/MathCommon.h` |
| Plane | `Engine/Core/Include/Genesis/Core/Math/Plane.h` |
| Quaternion | `Engine/Core/Include/Genesis/Core/Math/Quat.h` |
| Ray | `Engine/Core/Include/Genesis/Core/Math/Ray.h` |
| Vec2 / Vec3 / Vec4 | `Engine/Core/Include/Genesis/Core/Math/Vec2.h` / `Vec3.h` / `Vec4.h` |

#### Memory
| Feature | Header | Source |
|---------|--------|--------|
| Allocator Interface | `Engine/Core/Include/Genesis/Core/Memory/Allocator.h` | — |
| Frame Allocator | `Engine/Core/Include/Genesis/Core/Memory/FrameAllocator.h` | `Engine/Core/Private/Memory/FrameAllocator.cpp` |
| Linear Allocator | `Engine/Core/Include/Genesis/Core/Memory/LinearAllocator.h` | `Engine/Core/Private/Memory/LinearAllocator.cpp` |
| Pool Allocator | `Engine/Core/Include/Genesis/Core/Memory/PoolAllocator.h` | `Engine/Core/Private/Memory/PoolAllocator.cpp` |
| Stack Allocator | `Engine/Core/Include/Genesis/Core/Memory/StackAllocator.h` | `Engine/Core/Private/Memory/StackAllocator.cpp` |
| System Allocator | `Engine/Core/Include/Genesis/Core/Memory/SystemAllocator.h` | `Engine/Core/Private/Memory/SystemAllocator.cpp` |

#### String & Misc
| Feature | Header | Source |
|---------|--------|--------|
| Assert | `Engine/Core/Include/Genesis/Core/Assert.h` | — |
| Result | `Engine/Core/Include/Genesis/Core/Result.h` | — |
| Types | `Engine/Core/Include/Genesis/Core/Types.h` | — |
| String | `Engine/Core/Include/Genesis/Core/String/String.h` | `Engine/Core/Private/String/String.cpp` |
| String ID | `Engine/Core/Include/Genesis/Core/String/StringId.h` | `Engine/Core/Private/String/StringId.cpp` |
| String View | `Engine/Core/Include/Genesis/Core/String/StringView.h` | — |
| Logging | `Engine/Core/Include/Genesis/Core/Log/Log.h` | `Engine/Core/Private/Log/Log.cpp` |

---

### ECS (Entity Component System)
| Feature | Header | Source |
|---------|--------|--------|
| Archetype | `Engine/ECS/Include/Genesis/ECS/Archetype.h` | `Engine/ECS/Private/Archetype.cpp` |
| Command Buffer | `Engine/ECS/Include/Genesis/ECS/CommandBuffer.h` | `Engine/ECS/Private/CommandBuffer.cpp` |
| Component Info | `Engine/ECS/Include/Genesis/ECS/ComponentInfo.h` | — |
| Entity | `Engine/ECS/Include/Genesis/ECS/Entity.h` | — |
| Query | `Engine/ECS/Include/Genesis/ECS/Query.h` | — |
| Registry | `Engine/ECS/Include/Genesis/ECS/Registry.h` | `Engine/ECS/Private/Registry.cpp` |
| System Interface | `Engine/ECS/Include/Genesis/ECS/System.h` | — |
| System Scheduler | `Engine/ECS/Include/Genesis/ECS/SystemScheduler.h` | `Engine/ECS/Private/SystemScheduler.cpp` |

---

### Job System
| Feature | Header | Source |
|---------|--------|--------|
| Job | `Engine/JobSystem/Include/Genesis/JobSystem/Job.h` | — |
| Job System | `Engine/JobSystem/Include/Genesis/JobSystem/JobSystem.h` | `Engine/JobSystem/Private/JobSystem.cpp` |
| Counter | `Engine/JobSystem/Include/Genesis/JobSystem/Counter.h` | `Engine/JobSystem/Private/Counter.cpp` |
| Parallel For | `Engine/JobSystem/Include/Genesis/JobSystem/ParallelFor.h` | `Engine/JobSystem/Private/ParallelFor.cpp` |
| Worker Thread | `Engine/JobSystem/Include/Genesis/JobSystem/WorkerThread.h` | `Engine/JobSystem/Private/WorkerThread.cpp` |
| Work-Stealing Queue | `Engine/JobSystem/Include/Genesis/JobSystem/WorkStealingQueue.h` | `Engine/JobSystem/Private/WorkStealingQueue.cpp` |

---

### Physics
| Feature | Header | Source |
|---------|--------|--------|
| Physics Components (`PhysicsBodyComponent`, `ColliderComponent`) | `Engine/Physics/Include/Genesis/Physics/PhysicsComponents.h` | — |
| Uniform Grid Broadphase | `Engine/Physics/Include/Genesis/Physics/PhysicsBroadphase.h` | `Engine/Physics/Private/PhysicsBroadphase.cpp` |
| Primitive Narrowphase Contacts (Box/Sphere/Capsule/Plane + Mesh-as-bounds support) | `Engine/Physics/Include/Genesis/Physics/PhysicsNarrowphase.h` | `Engine/Physics/Private/PhysicsNarrowphase.cpp` |
| Physics Queries (`Raycast`, `OverlapSphere`, `SweepCapsule`) | `Engine/Physics/Include/Genesis/Physics/PhysicsQueries.h` | `Engine/Physics/Private/PhysicsQueries.cpp` |
| Physics Fixed-Step Resolution System | `Engine/Physics/Include/Genesis/Physics/PhysicsSystem.h` | `Engine/Physics/Private/PhysicsSystem.cpp` |
| Gameplay Character Controller Physics System | `Engine/Physics/Include/Genesis/Physics/CharacterControllerSystem.h` | `Engine/Physics/Private/CharacterControllerSystem.cpp` |
| Vertical Slice Runtime Gameplay Bridge (auto-player bootstrap, interact/damage/zone event emission, camera follow drive) | `Engine/Physics/Include/Genesis/Physics/CharacterControllerSystem.h` | `Engine/Physics/Private/CharacterControllerSystem.cpp` |
| Primitive Default Collider Authoring (auto-attach collider on primitive creation) | `Engine/Physics/Include/Genesis/Physics/PhysicsComponents.h` | `Editor/Private/EditorApp.cpp`, `Editor/Private/Panels/HierarchyPanel.cpp` |
| Collider Inspector Authoring UI | `Engine/Physics/Include/Genesis/Physics/PhysicsComponents.h` | `Editor/Private/Panels/InspectorPanel.cpp` |
| Collider Scene Persistence (`COL` suffix, scene v21) | `Engine/Physics/Include/Genesis/Physics/PhysicsComponents.h` | `Engine/Scene/Private/SceneSerializer.cpp` |

---

### Platform
| Feature | Header | Source |
|---------|--------|--------|
| File System | `Engine/Platform/Include/Genesis/Platform/FileSystem.h` | `Engine/Platform/Private/FileSystem.cpp` |
| File Watcher | `Engine/Platform/Include/Genesis/Platform/FileWatcher.h` | `Engine/Platform/Private/FileWatcher.cpp` |
| Input | `Engine/Platform/Include/Genesis/Platform/Input.h` | `Engine/Platform/Private/Input.cpp` |
| Platform | `Engine/Platform/Include/Genesis/Platform/Platform.h` | `Engine/Platform/Private/Platform.cpp` |
| Threading | `Engine/Platform/Include/Genesis/Platform/Threading.h` | `Engine/Platform/Private/Threading.cpp` |
| Timer | `Engine/Platform/Include/Genesis/Platform/Timer.h` | `Engine/Platform/Private/Timer.cpp` |
| Window | `Engine/Platform/Include/Genesis/Platform/Window.h` | `Engine/Platform/Private/Window.cpp` |

---

### Renderer
#### Public API
| Feature | Header | Source |
|---------|--------|--------|
| Frame Graph | `Engine/Renderer/Include/Genesis/Renderer/FrameGraph.h` | `Engine/Renderer/Private/Vulkan/FrameGraph.cpp` |
| ImGui Style | `Engine/Renderer/Include/Genesis/Renderer/ImGuiStyle.h` | `Engine/Renderer/Private/ImGuiStyle.cpp` |
| Renderer | `Engine/Renderer/Include/Genesis/Renderer/Renderer.h` | `Engine/Renderer/Private/Vulkan/Renderer.cpp` |
| Editor Selection Renderer Passes (ID buffer, selected mask, edge detect, composite, async pick readback) | `Engine/Renderer/Include/Genesis/Renderer/Renderer.h` | `Engine/Renderer/Private/Vulkan/Renderer.cpp` / `Engine/Renderer/Private/Vulkan/VulkanBindless.cpp` |
| Editor Bounds Overlay Pass (reusable wire cube mesh draw over viewport depth/color) | `Engine/Renderer/Include/Genesis/Renderer/Renderer.h` | `Engine/Renderer/Private/Vulkan/Renderer.cpp` |
| Editor Wire Primitive Overlay Pass (cube/sphere/capsule/cylinder/cone/hemisphere/grid debug wire draws) | `Engine/Renderer/Include/Genesis/Renderer/Renderer.h` | `Engine/Renderer/Private/Vulkan/Renderer.cpp` / `Editor/Private/EditorAssets.cpp` / `Editor/Private/EditorApp.cpp` |
| Renderer Frame Pacing Stats (presented FPS + avg/P95/P99/jitter + skip ratio) | `Engine/Renderer/Include/Genesis/Renderer/Renderer.h` | `Engine/Renderer/Private/Vulkan/Renderer.cpp` |
| Renderer Present-Interval Pacing Metrics (avg/p95/p99/jitter) | `Engine/Renderer/Include/Genesis/Renderer/Renderer.h` | `Engine/Renderer/Private/Vulkan/Renderer.cpp` |
| Runtime Bindless Texture Registration (RGBA8 uploads + GPU mip generation fallback) | `Engine/Renderer/Include/Genesis/Renderer/Renderer.h` | `Engine/Renderer/Private/Vulkan/Renderer.cpp` / `Engine/Renderer/Private/Vulkan/VulkanMemory.cpp` / `Engine/Renderer/Private/Vulkan/VulkanBindless.cpp` |
| Bindless Scene Mesh Residency Preparation (explicit scene-mesh cache upload seam used before runtime draw flush) | `Engine/Renderer/Include/Genesis/Renderer/Renderer.h` | `Engine/Renderer/Private/Vulkan/Renderer.cpp` |
| Skeletal GPU Skinning (bone palette SSBO upload + skinned scene/shadow pipelines) | `Engine/Renderer/Include/Genesis/Renderer/Renderer.h` / `Engine/Renderer/Private/Vulkan/VulkanBindless.h` | `Engine/Renderer/Private/Vulkan/Renderer.cpp` / `Engine/Renderer/Private/Vulkan/VulkanBindless.cpp` / `Engine/Renderer/Shaders/BindlessSkinned.vert.glsl` / `Engine/Renderer/Shaders/ShadowSkinned.vert.glsl` |
| Multi-Light Submission (directional + bounded point/spot arrays) | `Engine/Renderer/Include/Genesis/Renderer/Renderer.h` | `Engine/Renderer/Private/Vulkan/Renderer.cpp` / `Engine/Renderer/Private/Vulkan/VulkanBindless.h` / `Engine/Renderer/Shaders/LightingPass.frag.glsl` / `Engine/Renderer/Shaders/Bindless.frag.glsl` |
| Skybox Rendering (Gradient/Cubemap modes with fullscreen pass + sky ambient fallback payload) | `Engine/Renderer/Include/Genesis/Renderer/Renderer.h` | `Engine/Renderer/Private/Vulkan/Renderer.cpp` / `Engine/Renderer/Private/Vulkan/VulkanBindless.h` / `Engine/Renderer/Shaders/Skybox.frag.glsl` |
| SSAO Post Process (half-resolution gather + depth-aware blur + multiplicative composite) | `Engine/Renderer/Include/Genesis/Renderer/Renderer.h` | `Engine/Renderer/Private/Vulkan/Renderer.cpp` / `Engine/Renderer/Shaders/SSAO.frag.glsl` / `Engine/Renderer/Shaders/SSAOBlur.frag.glsl` / `Engine/Renderer/Shaders/SSAOComposite.frag.glsl` / `Engine/Runtime/Private/MainLoop.cpp` / `Editor/Private/EditorApp.cpp` |
| Bloom Post Process (extract + composite fullscreen passes, driven by scene post settings) | `Engine/Renderer/Include/Genesis/Renderer/Renderer.h` / `Engine/Scene/Include/Genesis/Scene/PostProcessSettingsComponent.h` | `Engine/Renderer/Private/Vulkan/Renderer.cpp` / `Engine/Renderer/Shaders/BloomExtract.frag.glsl` / `Engine/Renderer/Shaders/BloomComposite.frag.glsl` / `Engine/Runtime/Private/MainLoop.cpp` / `Editor/Private/EditorApp.cpp` |
| Minimal Screen-Space Refraction (opaque HDR scene snapshot + `Translucent` transparent refraction path with editor-exposed `Refraction IOR`/`Refraction Thickness` controls) | `Engine/Renderer/Include/Genesis/Renderer/Renderer.h` | `Engine/Renderer/Private/Vulkan/Renderer.cpp` / `Engine/Renderer/Shaders/TransparentRefraction.frag.glsl` / `Editor/Games/Sandbox/CMakeLists.txt` / `Editor/Private/Panels/MaterialEditorPanel.cpp` |
| Deferred Post-Processing Stage (FXAA + TAA with camera jitter/reprojection motion vectors/history UV reprojection + full SMAA 3-pass with depth-aware edge detect and SMAA/SMAA x2/SMAA x4 modes + MSAA x2/x4/x8 mode routing + SSAO + distance fog + exposure manual/auto + bloom + tone mapping + gamma + color grading saturation implemented) | `Engine/Renderer/Include/Genesis/Renderer/Renderer.h` / `Engine/Scene/Include/Genesis/Scene/PostProcessSettingsComponent.h` | `Engine/Renderer/Private/Vulkan/Renderer.cpp` / `Engine/Renderer/Private/Vulkan/VulkanBindless.h` / `Engine/Renderer/Shaders/FXAA.frag.glsl` / `Engine/Renderer/Shaders/TAA.frag.glsl` / `Engine/Renderer/Shaders/SMAAEdge.frag.glsl` / `Engine/Renderer/Shaders/SMAABlend.frag.glsl` / `Engine/Renderer/Shaders/SMAA.frag.glsl` / `Engine/Renderer/Shaders/BloomExtract.frag.glsl` / `Engine/Renderer/Shaders/BloomComposite.frag.glsl` / `Engine/Renderer/Shaders/DeferredLighting.frag.glsl` / `Engine/Renderer/Shaders/LightingPass.frag.glsl` / `Engine/Renderer/Shaders/Bindless.frag.glsl` / `Engine/Runtime/Private/MainLoop.cpp` / `Editor/Private/EditorApp.cpp` / `Editor/Private/Panels/PostProcessSettingsPanel.cpp` / `Engine/Scene/Private/SceneSerializer.cpp` |
| Deferred Rendering (G-Buffer geometry pass + fullscreen `DeferredLighting` pass: multiple targets including albedo, normals, metallic, roughness, emissive, and explicit material metadata; hybrid deferred MSAA uses fixed-function resolve for safe attachments plus a depth-guided representative-sample resolve for packed normal/material metadata, with explicit 1x fallback if the resolve stage is unavailable) | `Engine/Renderer/Include/Genesis/Renderer/Renderer.h` | `Engine/Renderer/Private/Vulkan/Renderer.cpp` / `Engine/Renderer/Private/Vulkan/VulkanPipeline.h` / `Engine/Renderer/Private/Vulkan/VulkanPipeline.cpp` / `Engine/Renderer/Private/Vulkan/VulkanMemory.h` / `Engine/Renderer/Private/Vulkan/VulkanMemory.cpp` / `Engine/Renderer/Private/Vulkan/VulkanBindless.h` / `Engine/Renderer/Shaders/GBuffer.frag.glsl` / `Engine/Renderer/Shaders/DeferredLighting.frag.glsl` / `Engine/Renderer/Shaders/DeferredMsaaResolve.frag.glsl` |
| Skylight IBL (Capture Scene/Specified Cubemap, BRDF LUT, diffuse+specular environment lighting) | `Engine/Renderer/Include/Genesis/Renderer/Renderer.h` | `Engine/Renderer/Private/Vulkan/Renderer.cpp` / `Engine/Renderer/Private/Vulkan/VulkanBindless.h` / `Engine/Renderer/Shaders/LightingPass.frag.glsl` / `Engine/Renderer/Shaders/Bindless.frag.glsl` |
| RHI (Render Hardware Interface) | `Engine/Renderer/Include/Genesis/Renderer/RHI.h` | — |
| Shadow Mode & RT Tier Types (`ShadowMode` RayTraced vs CSMDebug; `RTPerformanceTier`) | `Engine/Renderer/Include/Genesis/Renderer/ShadowTypes.h` | — |

#### Vulkan Backend (Private)
| Feature | Header | Source |
|---------|--------|--------|
| Bindless Resources | `Engine/Renderer/Private/Vulkan/VulkanBindless.h` | `Engine/Renderer/Private/Vulkan/VulkanBindless.cpp` |
| Shared GPU Material ABI (single GLSL material-buffer layout include + C++ offset validation for the material SSBO contract) | `Engine/Renderer/Private/Vulkan/VulkanBindless.h` | `Engine/Renderer/Shaders/Shared/GpuMaterial.glslinc` / `Editor/Games/Sandbox/CMakeLists.txt` |
| Shared GPU Transform + Draw ABI (single GLSL includes + C++ offset validation for transform and per-draw indirection SSBO contracts) | `Engine/Renderer/Private/Vulkan/VulkanBindless.h` | `Engine/Renderer/Shaders/Shared/GpuTransform.glslinc` / `Engine/Renderer/Shaders/Shared/GpuDrawParameters.glslinc` / `Editor/Games/Sandbox/CMakeLists.txt` |
| Bindless Draw-Parameter Indirection (per-draw material + selection lookup seam for scene/selection/shadow shaders) | `Engine/Renderer/Private/Vulkan/VulkanBindless.h` | `Engine/Renderer/Private/Vulkan/VulkanBindless.cpp` / `Engine/Renderer/Private/Vulkan/Renderer.cpp` / `Engine/Renderer/Shaders/Bindless.vert.glsl` / `Engine/Renderer/Shaders/BindlessSkinned.vert.glsl` / `Engine/Renderer/Shaders/EditorSelectionMask.vert.glsl` / `Engine/Renderer/Shaders/EditorSelectionId.frag.glsl` / `Engine/Renderer/Shaders/EditorSelectionMask.frag.glsl` / `Engine/Renderer/Shaders/Shadow.vert.glsl` / `Engine/Renderer/Shaders/ShadowSkinned.vert.glsl` |
| Renderer-Owned Bindless Slot Lifecycle (idle in-place refresh for internal render targets, live replacement retirement for RT shadow swaps, shared offscreen teardown ownership) | `Engine/Renderer/Private/Vulkan/VulkanBindless.h` | `Engine/Renderer/Private/Vulkan/VulkanBindless.cpp` / `Engine/Renderer/Private/Vulkan/Renderer.cpp` |
| Command Buffers | `Engine/Renderer/Private/Vulkan/VulkanCommands.h` | `Engine/Renderer/Private/Vulkan/VulkanCommands.cpp` |
| Descriptor Sets | `Engine/Renderer/Private/Vulkan/VulkanDescriptors.h` | `Engine/Renderer/Private/Vulkan/VulkanDescriptors.cpp` |
| Device | `Engine/Renderer/Private/Vulkan/VulkanDevice.h` | `Engine/Renderer/Private/Vulkan/VulkanDevice.cpp` |
| Memory (VMA) | `Engine/Renderer/Private/Vulkan/VulkanMemory.h` | `Engine/Renderer/Private/Vulkan/VulkanMemory.cpp` |
| Ray Tracing Acceleration Structures (BLAS per submesh range, TLAS stats feed) | `Engine/Renderer/Private/Vulkan/VulkanAccelStructure.h` | `Engine/Renderer/Private/Vulkan/VulkanAccelStructure.cpp` / `Renderer.cpp` |
| RT Shadows (ray-traced shadow orchestration) | `Engine/Renderer/Private/Vulkan/VulkanRTShadows.h` | `Engine/Renderer/Private/Vulkan/VulkanRTShadows.cpp` |
| RT Candidate Hit Confirmation (masked/transparent alpha + wind-deformed triangle validation) | `Engine/Renderer/Private/Vulkan/VulkanRTShadows.h` | `Engine/Renderer/Shaders/RTShadow.comp.glsl` / `Engine/Renderer/Private/Vulkan/VulkanRTShadows.cpp` / `Engine/Renderer/Private/Vulkan/Renderer.cpp` |
| GPU-Driven Rendering (indexed-indirect scene execution with low/mid-end threshold fallback) | `Engine/Renderer/Include/Genesis/Renderer/Renderer.h` | `Engine/Renderer/Private/Vulkan/Renderer.cpp` |
| RT Shadow Culling (light flags, distance/screen/size filtering, shadow LOD, fully-lit skipping) | `Engine/Renderer/Include/Genesis/Renderer/Renderer.h` / `Engine/Renderer/Private/Vulkan/VulkanRTShadows.h` | `Engine/Renderer/Private/Vulkan/Renderer.cpp` / `Engine/Renderer/Private/Vulkan/VulkanRTShadows.cpp` / `Engine/Renderer/Shaders/RTShadow.comp.glsl` |
| Shadow Denoiser | `Engine/Renderer/Private/Vulkan/VulkanShadowDenoiser.h` | `Engine/Renderer/Private/Vulkan/VulkanShadowDenoiser.cpp` |
| Pipelines | `Engine/Renderer/Private/Vulkan/VulkanPipeline.h` | `Engine/Renderer/Private/Vulkan/VulkanPipeline.cpp` |
| Shaders | `Engine/Renderer/Private/Vulkan/VulkanShader.h` | `Engine/Renderer/Private/Vulkan/VulkanShader.cpp` |
| Swapchain | `Engine/Renderer/Private/Vulkan/VulkanSwapchain.h` | `Engine/Renderer/Private/Vulkan/VulkanSwapchain.cpp` |
| Synchronisation (poll-first bounded fence waits) | `Engine/Renderer/Private/Vulkan/VulkanSync.h` | `Engine/Renderer/Private/Vulkan/VulkanSync.cpp` |
| Swapchain Present Mode Selection (VSync on/off preference) | `Engine/Renderer/Private/Vulkan/VulkanSwapchain.h` | `Engine/Renderer/Private/Vulkan/VulkanSwapchain.cpp` |
| Cascaded Shadow Maps (CSM splits + atlas shadow pass + PCF; selected when `ShadowMode::CSMDebug`) | `Engine/Renderer/Include/Genesis/Renderer/Renderer.h` / `Engine/Renderer/Include/Genesis/Renderer/ShadowTypes.h` | `Engine/Renderer/Private/Vulkan/Renderer.cpp` / `Engine/Renderer/Shaders/DeferredLighting.frag.glsl` |

---

### Gameplay
| Feature | Header | Source |
|---------|--------|--------|
| Gameplay World Layer (`GameplayWorld`) | `Engine/Gameplay/Include/Genesis/Gameplay/GameplayWorld.h` | `Engine/Gameplay/Private/GameplayWorld.cpp` |
| Gameplay Subsystem Interface (`GameplaySystem`) | `Engine/Gameplay/Include/Genesis/Gameplay/GameplaySystem.h` | — |
| Gameplay Subsystem Registry | `Engine/Gameplay/Include/Genesis/Gameplay/GameplaySubsystemRegistry.h` | `Engine/Gameplay/Private/GameplaySubsystemRegistry.cpp` |
| Input Action Mapping Definitions | `Engine/Gameplay/Include/Genesis/Gameplay/InputActionMap.h` | — |
| Input Action Runtime Evaluation (`Pressed/Held/Released`, axis values, context filtering, dead zones) | `Engine/Gameplay/Include/Genesis/Gameplay/InputActionRuntime.h` | `Engine/Gameplay/Private/InputActionRuntime.cpp` |
| Gameplay Event Queue (frame/fixed/deferred double buffers) | `Engine/Gameplay/Include/Genesis/Gameplay/GameplayEventQueue.h` | `Engine/Gameplay/Private/GameplayEventQueue.cpp` |
| Gameplay Tags (`GameplayTag`, `GameplayTagRegistry`) | `Engine/Gameplay/Include/Genesis/Gameplay/GameplayTag.h` | `Engine/Gameplay/Private/GameplayTag.cpp` |
| Basic Gameplay Components (`CharacterController`, `CameraFollow`, `Health`, `Team`, `Interactable`, `DamageOnContact`, `Lifetime`) | `Engine/Gameplay/Include/Genesis/Gameplay/GameplayComponents.h` | — |
| Gameplay Tag Container + Ability Components (`GameplayTagSetComponent`, `AbilityComponent`) | `Engine/Gameplay/Include/Genesis/Gameplay/GameplayComponents.h` | — |
| Ability Execution System (`CanActivate/Activate/Tick/End` with event emission) | `Engine/Gameplay/Include/Genesis/Gameplay/AbilitySystem.h` | `Engine/Gameplay/Private/AbilitySystem.cpp` |
| Script-Driven Character Controller Intent State (`scriptDriven`, scripted move/jump latches) | `Engine/Gameplay/Include/Genesis/Gameplay/GameplayComponents.h` | `Engine/Physics/Private/CharacterControllerSystem.cpp` / `Engine/Runtime/Private/LuaScriptSystem.cpp` |

---

### Runtime
| Feature | Header | Source |
|---------|--------|--------|
| Debug Overlay | `Engine/Runtime/Include/Genesis/Runtime/DebugOverlay.h` | `Engine/Runtime/Private/DebugOverlay.cpp` |
| RT Shadow Culling Debug Controls (toggle panel) | `Engine/Runtime/Include/Genesis/Runtime/DebugOverlay.h` | `Engine/Runtime/Private/DebugOverlay.cpp` |
| Engine Config | `Engine/Runtime/Include/Genesis/Runtime/EngineConfig.h` | `Engine/Runtime/Private/EngineConfig.cpp` |
| Engine Context | `Engine/Runtime/Include/Genesis/Runtime/EngineContext.h` | `Engine/Runtime/Private/EngineContext.cpp` |
| Fly Camera (Runtime) | `Engine/Runtime/Include/Genesis/Runtime/FlyCamera.h` | `Engine/Runtime/Private/FlyCamera.cpp` |
| Animator Event Notify Bridge (`Animator.StateEnter` / `Animator.StateExit` gameplay event emission from animator state diffs) | `Engine/Runtime/Include/Genesis/Runtime/AnimatorEventSystem.h` | `Engine/Runtime/Private/AnimatorEventSystem.cpp` / `Editor/Private/EditorApp.cpp` |
| Lua Gameplay Script Runtime (entity lifecycle callbacks, bindings, multi-script-per-entity execution/state, public/private numeric script variable channels with `Public`/`Private` module defaults, public animator script-variable channel (`PublicAnimators`), edit-mode variable discovery hook, animator parameter/controller bridge APIs, script-driven character-controller submission) | `Engine/Runtime/Include/Genesis/Runtime/LuaScriptSystem.h` / `Engine/Gameplay/Include/Genesis/Gameplay/GameplayComponents.h` | `Engine/Runtime/Private/LuaScriptSystem.cpp` / `Editor/Private/Panels/InspectorPanel.cpp` |
| Main Loop | `Engine/Runtime/Include/Genesis/Runtime/MainLoop.h` | `Engine/Runtime/Private/MainLoop.cpp` |
| Shared Material Resolver (material asset cache, importer slot fallback, runtime texture-slot binding, shared draw-packet material application) | `Engine/Runtime/Include/Genesis/Runtime/MaterialResolver.h` | `Engine/Runtime/Private/MaterialResolver.cpp` / `Engine/Runtime/Private/MainLoop.cpp` / `Editor/Private/EditorApp.cpp` |
| Runtime Scene Mesh Submission Boundary (frame-local gather, stable material/batch-key preparation, visible mesh/texture residency prep, then renderer flush over runtime-owned packets) | `Engine/Runtime/Include/Genesis/Runtime/MainLoop.h` | `Engine/Runtime/Private/MainLoop.cpp` |
| Runtime Scene Frustum Culling (Unity-style conservative per-submesh bounds/sphere test) | `Engine/Runtime/Include/Genesis/Runtime/MainLoop.h` / `Engine/Core/Include/Genesis/Core/Math/Frustum.h` | `Engine/Runtime/Private/MainLoop.cpp` / `Engine/Core/Include/Genesis/Core/Math/Frustum.h` |
| Module Manager | `Engine/Runtime/Include/Genesis/Runtime/ModuleManager.h` | `Engine/Runtime/Private/ModuleManager.cpp` |
| Render Prep System | `Engine/Runtime/Include/Genesis/Runtime/RenderPrepSystem.h` | `Engine/Runtime/Private/RenderPrepSystem.cpp` |
| Runtime Skeletal Submission (per-entity pose upload + skinned draw metadata) | `Engine/Scene/Include/Genesis/Scene/SkeletalAnimationComponent.h` | `Engine/Runtime/Private/MainLoop.cpp` |
| Tracy CPU/GPU Profiling Wrappers | `Engine/Runtime/Include/Genesis/Runtime/Profiling/CPUTimer.h` / `GPUTimer.h` / `ProfilerManager.h` | `Engine/Runtime/Private/Profiling/ProfilerManager.cpp` |
| Profiler Frame Render Snapshot (Render FPS + Pacing in frame records) | `Engine/Runtime/Include/Genesis/Runtime/Profiling/ProfilerManager.h` | `Engine/Renderer/Private/Vulkan/Renderer.cpp` |
| Tiled Light Culling (per-tile point/spot masks consumed by lighting shaders) | `Engine/Renderer/Private/Vulkan/VulkanBindless.h` | `Engine/Renderer/Private/Vulkan/Renderer.cpp` / `Engine/Renderer/Shaders/Bindless.frag.glsl` / `Engine/Renderer/Shaders/LightingPass.frag.glsl` |
| Tracy Client Build Integration | `Engine/Runtime/CMakeLists.txt` | `${tracy_SOURCE_DIR}/public/TracyClient.cpp` |

---

### Scene
| Feature | Header | Source |
|---------|--------|--------|
| Camera | `Engine/Scene/Include/Genesis/Scene/Camera.h` | `Engine/Scene/Private/Camera.cpp` |
| Camera Component | `Engine/Scene/Include/Genesis/Scene/CameraComponent.h` | — |
| Camera System | `Engine/Scene/Include/Genesis/Scene/CameraSystem.h` | `Engine/Scene/Private/CameraSystem.cpp` |
| Light Component | `Engine/Scene/Include/Genesis/Scene/LightComponent.h` | — |
| Directional RT Shadow Settings Persistence (distance/bias/dynamic scaling/max override save+load) | `Engine/Scene/Include/Genesis/Scene/LightComponent.h` | `Engine/Scene/Private/SceneSerializer.cpp` / `Editor/Private/Panels/InspectorPanel.cpp` / `Engine/Runtime/Private/MainLoop.cpp` / `Editor/Private/EditorApp.cpp` |
| Skylight Source + Recapture Settings (capture mode, realtime/manual recapture, specified cubemap faces) | `Engine/Scene/Include/Genesis/Scene/LightComponent.h` | `Engine/Scene/Private/SceneSerializer.cpp` / `Editor/Private/Panels/InspectorPanel.cpp` / `Engine/Runtime/Private/MainLoop.cpp` / `Editor/Private/EditorApp.cpp` |
| Name Component | `Engine/Scene/Include/Genesis/Scene/NameComponent.h` | — |
| Material Component | `Engine/Scene/Include/Genesis/Scene/MaterialComponent.h` | — |
| Material Authoring (Lit/Unlit/Translucent; opaque/masked/transparent alpha; UV repeat/wrap; tiling/offset; scroll/rotation speeds; scalar roughness/specular/metallic; base color; albedo/normal asset refs) | `Engine/Scene/Include/Genesis/Scene/MaterialComponent.h` / `Engine/Scene/Include/Genesis/Scene/MaterialSource.h` | `Engine/Scene/Private/MaterialSource.cpp` / `Engine/Renderer/Private/Vulkan/VulkanBindless.h` / `Engine/Renderer/Shaders/GBuffer.frag.glsl` / `Engine/Renderer/Shaders/Bindless.frag.glsl` / `Engine/Renderer/Shaders/DeferredLighting.frag.glsl` |
| Material Texture Fields (Albedo/Normal + Intensity) | `Engine/Scene/Include/Genesis/Scene/MaterialComponent.h` / `Engine/Scene/Include/Genesis/Scene/MaterialSource.h` | `Engine/Scene/Private/MaterialSource.cpp` |
| Material File (.gmat) IO | `Engine/Scene/Include/Genesis/Scene/MaterialSource.h` | `Engine/Scene/Private/MaterialSource.cpp` |
| Terrain Component (signed heightmap-backed terrain authoring data, chunk layout metadata, per-chunk runtime mesh state, paint layers, named weight-layer channel mapping, CPU/GPU terrain weightmaps) | `Engine/Scene/Include/Genesis/Scene/TerrainComponent.h` | `Engine/Scene/Private/TerrainPaint.cpp` |
| Terrain Paint Layers / Weightmaps (Manual Paint and Auto Placement layer types, fixed RGBA render-channel assignment, Bottom/Middle/Top auto material slots, dirty-region effective weight generation, debounced editor auto updates, effective weightmap uploads shared by terrain rendering and foliage filters) | `Engine/Scene/Include/Genesis/Scene/TerrainComponent.h` | `Engine/Scene/Private/TerrainPaint.cpp` / `Editor/Private/EditorApp.cpp` / `Engine/Runtime/Private/MainLoop.cpp` |
| FoliageWorld v2 (type registry + stable instance storage + spatial clusters + cluster batch rebuild, dedicated add/remove foliage mutation APIs, runtime dedicated `RenderVisibleFoliage` submit path) | `Engine/Scene/Include/Genesis/Scene/TerrainComponent.h` / `Engine/Runtime/Include/Genesis/Runtime/MainLoop.h` | `Engine/Scene/Private/TerrainFoliage.cpp` / `Engine/Scene/Private/TerrainPaint.cpp` / `Engine/Runtime/Private/MainLoop.cpp` |
| Procedural Grass v2 (density map painting, CPU visible-tile dispatch selection, GPU compute candidate generation, terrain height/weight sampling, append-counter instance output, indirect indexed grass rendering, CPU fallback mode, editor/runtime debug stats) | `Engine/Scene/Include/Genesis/Scene/TerrainComponent.h` / `Engine/Renderer/Include/Genesis/Renderer/Renderer.h` | `Engine/Scene/Private/TerrainFoliage.cpp` / `Engine/Runtime/Private/MainLoop.cpp` / `Engine/Renderer/Private/Vulkan/Renderer.cpp` / `Engine/Renderer/Shaders/ProceduralGrassGenerate.comp.glsl` / `Editor/Private/EditorApp.cpp` |
| Terrain Mesh Generation (heightmap chunk layout helpers, seam-expanded dirty-region overlap marking, per-chunk render mesh vertex/index generation) | `Engine/Scene/Include/Genesis/Scene/TerrainMeshGenerator.h` | `Engine/Scene/Private/TerrainMeshGenerator.cpp` |
| Terrain Heightmap Workflows (flat/noise base generation, terrain-local frequency noise controls in Create/Manage, PNG/JPG/BMP/TGA import with bilinear resize, PNG export, flip/invert/normalize settings) | `Engine/Scene/Include/Genesis/Scene/TerrainHeightmap.h` | `Engine/Scene/Private/TerrainHeightmap.cpp` / `Editor/Private/EditorApp.cpp` |
| Terrain Brush Editing (shared brush context/falloff, sculpt/smooth/flatten/noise heightmap mutation, flatten target sampling, signed noise modes, dirty-region chunk marking) | `Engine/Scene/Include/Genesis/Scene/TerrainEditing.h` | `Engine/Scene/Private/TerrainEditing.cpp` |
| Terrain Interaction Queries (chunk bounds, transformed world-to-sample conversion, heightfield-cell terrain raycasts) | `Engine/Scene/Include/Genesis/Scene/TerrainInteraction.h` | `Engine/Scene/Private/TerrainInteraction.cpp` |
| Terrain Dirty Rebuild System (dirty chunk scan, chunk-budgeted runtime mesh upload, manual full-terrain rebuild entry point, auto-rebuild gating) | `Engine/Scene/Include/Genesis/Scene/TerrainSystem.h` | `Engine/Scene/Private/TerrainSystem.cpp` / `Editor/Private/EditorApp.cpp` / `Engine/Runtime/Private/MainLoop.cpp` |
| Shared Distance LOD Selection (distance thresholds, hysteresis, clamped LOD index selection) | `Engine/Scene/Include/Genesis/Scene/LodSelection.h` | `Engine/Scene/Private/LodSelection.cpp` / `Engine/Scene/Private/TerrainSystem.cpp` / `Engine/Runtime/Private/MainLoop.cpp` / `Editor/Private/EditorApp.cpp` |
| Terrain Scene Persistence (`TRN` + `THD` terrain blocks, paint `TPL` + weightmap `TSM`/`TSW` blocks with layer-channel mapping, heightmap serialization, chunk-resolution persistence, legacy TerrainPatch recovery) | `Engine/Scene/Include/Genesis/Scene/TerrainComponent.h` | `Engine/Scene/Private/SceneSerializer.cpp` |
| Generic Node Graph Primitives (`NodeGraph`, `GraphNode`, `GraphPin`, `GraphLink`, `GraphAsset`, `GraphInstance`, graph-space node `position`/`size`, pin `nodeId` ownership) | `Engine/Scene/Include/Genesis/Scene/NodeGraph.h` | `Engine/Scene/Private/NodeGraph.cpp` |
| Animator Source File (.ganimator) IO (controller source path resolution + graph payload load/write) | `Engine/Scene/Include/Genesis/Scene/AnimatorSource.h` | `Engine/Scene/Private/AnimatorSource.cpp` |
| Imported Mesh Slot Material Fallback (importer-extracted `{meshStem}_matN.gmat` recovery for per-slot mesh materials) | `Engine/Scene/Include/Genesis/Scene/MaterialSource.h` / `Engine/Scene/Include/Genesis/Scene/MeshComponent.h` | `Engine/Scene/Private/MaterialSource.cpp` / `Tools/GenesisImporter/Main.cpp` |
| Mesh Component | `Engine/Scene/Include/Genesis/Scene/MeshComponent.h` | — |
| Mesh Asset LOD Descriptor Data (`MeshLOD`, per-asset `lods`, automatic `LOD 0` fallback for legacy mesh descriptors) | `Engine/Asset/Include/Genesis/Asset/AssetDescriptor.h` | `Engine/Asset/Private/AssetDescriptor.cpp` / `Engine/Asset/Private/AssetDatabase.cpp` |
| Skeletal Animation Data + Components (`Skeleton`, `SkeletalMesh`, `AnimationClip`, `AnimationPlayerComponent`, `SkeletalPoseComponent`) | `Engine/Scene/Include/Genesis/Scene/SkeletalAnimationComponent.h` | — |
| Animator State Machine + Blend Tree + Layer Data (`AnimatorComponent`, optional `controllerAssetId`, graph-backed `OutputPoseNode`/`StateGraphNode` ownership, states, transitions, parameters, 1D/2D blend trees, layer masks/modes) | `Engine/Scene/Include/Genesis/Scene/SkeletalAnimationComponent.h` | — |
| Animator System (graph-root state-machine resolution, state transition evaluation, trigger consumption, compiled graph+layer cache evaluation, asset-backed standalone clip resolution for blend trees, multi-sample 2D weighting, layer sample emission) | `Engine/Scene/Include/Genesis/Scene/AnimatorSystem.h` | `Engine/Scene/Private/AnimatorSystem.cpp` |
| Animation System (clip sampling, interpolation, final bone matrices, manual blend-tree alpha mode, per-bone masked layer composition) | `Engine/Scene/Include/Genesis/Scene/AnimationSystem.h` | `Engine/Scene/Private/AnimationSystem.cpp` |
| Skeletal Animation Binding Refresh (shared editor/runtime pre-simulation binding, standalone skeleton dependency resolution, multi-asset clip-library assembly) | `Engine/Scene/Include/Genesis/Scene/SkeletalAnimationBinding.h` | `Engine/Scene/Private/SkeletalAnimationBinding.cpp` / `Editor/Private/EditorApp.cpp` / `Engine/Runtime/Private/MainLoop.cpp` |
| GLM Skeletal Sampling Utility (track sampling, local/global pose build, final `global * inverseBind` skinning palette) | `Engine/Scene/Include/Genesis/Scene/SkeletalAnimationGlm.h` | — |
| Animation Player Inspector Controls (play/pause, speed, selected clip index, runtime clip status, bind-pose restore on component removal) | `Engine/Scene/Include/Genesis/Scene/SkeletalAnimationComponent.h` | `Editor/Private/Panels/InspectorPanel.cpp` / `Editor/Private/EditorApp.cpp` |
| Animator Inspector Controls (component add/remove, Animator asset slot assign/clear, default state index, runtime state reset, parameter editing/trigger arming) | `Engine/Scene/Include/Genesis/Scene/SkeletalAnimationComponent.h` | `Editor/Private/Panels/InspectorPanel.cpp` |
| Animation System Authoring UI (single fused panel; reusable ImGui node editor with infinite grid, pan/zoom, node selection/drag, pin link creation, context-node creation, and subgraph double-click navigation; explicit graph/details delimitation; inline blend-tree authoring) | `Engine/Scene/Include/Genesis/Scene/SkeletalAnimationComponent.h` / `Editor/Include/Genesis/Editor/Graph/GraphEditor.h` | `Editor/Private/Graph/GraphEditor.cpp` / `Editor/Private/Panels/AnimationGraphPanel.cpp` / `Editor/Private/Panels/AnimatorBlendTreePanel.cpp` / `Editor/Private/EditorApp.cpp` |
| Animator Graph Scene Persistence (`AN` + `AG` + `AR` suffix payload, controller asset reference + asset-backed state/point motion references + state/transition/parameter/blend-tree authoring data, scene v50) | `Engine/Scene/Include/Genesis/Scene/SkeletalAnimationComponent.h` | `Engine/Scene/Private/SceneSerializer.cpp` |
| Script Component Variable Persistence (`SC` + `SCX` + `SCV` tokens for script paths, public/private numeric maps, and public animator variable paths; scene v51) | `Engine/Gameplay/Include/Genesis/Gameplay/GameplayComponents.h` | `Engine/Scene/Private/SceneSerializer.cpp` |
| Mesh Material Slots (per-slot AssetIDs) | `Engine/Scene/Include/Genesis/Scene/MeshComponent.h` | `Engine/Scene/Private/SceneSerializer.cpp` |
| Render Settings Component | `Engine/Scene/Include/Genesis/Scene/RenderSettingsComponent.h` | — |
| Post Process Settings Component | `Engine/Scene/Include/Genesis/Scene/PostProcessSettingsComponent.h` | — |
| Particle System Component (authoring params + shape emitters + billboard/mesh renderer settings + scene persistence + basic world rendering + selected-shape viewport visualizers) | `Engine/Scene/Include/Genesis/Scene/ParticleSystemComponent.h` | `Engine/Scene/Private/SceneSerializer.cpp` / `Engine/Runtime/Private/ModuleManager.cpp` / `Editor/Private/EditorApp.cpp` / `Engine/Runtime/Private/MainLoop.cpp` / `Editor/Private/Panels/InspectorPanel.cpp` / `Editor/Private/EditorAssets.cpp` |
| Prefab | `Engine/Scene/Include/Genesis/Scene/Prefab.h` | `Engine/Scene/Private/Prefab.cpp` |
| Scene Manager | `Engine/Scene/Include/Genesis/Scene/SceneManager.h` | `Engine/Scene/Private/SceneManager.cpp` |
| Scene Serializer | `Engine/Scene/Include/Genesis/Scene/SceneSerializer.h` | `Engine/Scene/Private/SceneSerializer.cpp` |
| Transform System | `Engine/Scene/Include/Genesis/Scene/TransformSystem.h` | `Engine/Scene/Private/TransformSystem.cpp` |
| World | `Engine/Scene/Include/Genesis/Scene/World.h` | `Engine/Scene/Private/World.cpp` |

---

## Editor

### Editor Core
| Feature | Header | Source |
|---------|--------|--------|
| Editor Application | `Editor/Include/Genesis/Editor/EditorApp.h` | `Editor/Private/EditorApp.cpp` |
| Panel Visibility Persistence (`.editor_panels.cfg`) | `Editor/Include/Genesis/Editor/EditorApp.h` | `Editor/Private/EditorApp.cpp` |
| Recent Scenes Persistence (`.editor_recent_scenes.cfg`) | `Editor/Include/Genesis/Editor/EditorApp.h` | `Editor/Private/EditorApp.cpp` |
| Per-Scene Editor Camera State (`<scene>.gscene.editorcam.cfg`) | `Editor/Include/Genesis/Editor/EditorApp.h` | `Editor/Private/EditorApp.cpp` |
| Scene Snapshot Save/Restore (`.editor_snapshot.gscene`) | `Editor/Include/Genesis/Editor/EditorApp.h` | `Editor/Private/EditorApp.cpp` |
| Editor Camera | `Editor/Include/Genesis/Editor/EditorCamera.h` | `Editor/Private/EditorCamera.cpp` |
| Editor Preferences (project-local persistence via `.editor_settings.cfg`, excludes scene-authored render/post settings) | `Editor/Include/Genesis/Editor/EditorPreferences.h` | `Editor/Private/EditorPreferences.cpp` / `Editor/Private/EditorApp.cpp` |
| Editor Selection Visualization Settings (outline/bounds mode, color, thickness, padding) | `Editor/Include/Genesis/Editor/EditorPreferences.h` | `Editor/Private/EditorPreferences.cpp` |
| Editor Collider Outline Visualization (true collider wire primitives: oriented box/plane/mesh-bounds, sphere, capsule; selected/all toggle, color settings persistence) | `Editor/Include/Genesis/Editor/EditorPreferences.h` / `Editor/Include/Genesis/Editor/EditorAssets.h` / `Engine/Renderer/Include/Genesis/Renderer/Renderer.h` | `Editor/Private/EditorPreferences.cpp` / `Editor/Private/EditorAssets.cpp` / `Editor/Private/EditorApp.cpp` / `Engine/Renderer/Private/Vulkan/Renderer.cpp` |
| Editor Camera Frustum Debug Visualization (near/far planes + frustum edge connectors with scene-transform alignment + settings persistence + selected-camera forced visibility in edit mode + simplified selected-camera view) | `Editor/Include/Genesis/Editor/EditorApp.h` / `Engine/Scene/Include/Genesis/Scene/CameraComponent.h` | `Editor/Private/EditorApp.cpp` |
| Startup Camera Transform Backfill (default camera transform creation + legacy loaded-scene camera transform repair) | `Engine/Scene/Include/Genesis/Scene/TransformSystem.h` / `Engine/Scene/Include/Genesis/Scene/CameraComponent.h` | `Engine/Runtime/Private/ModuleManager.cpp` |
| Editor Selection System (stable click pick, box selection, projected AABB debug) | `Editor/Include/Genesis/Editor/EditorSelectionSystem.h` | `Editor/Private/EditorSelectionSystem.cpp` |
| Editor Reusable Assets (unit wire cube for bounds rendering) | `Editor/Include/Genesis/Editor/EditorAssets.h` | `Editor/Private/EditorAssets.cpp` |
| Play Mode Runtime World Split (editor registry authoritative, runtime clone on Play/Stop discard) | `Editor/Include/Genesis/Editor/EditorApp.h` | `Editor/Private/EditorApp.cpp` |
| Runtime Play Startup Pipeline (clone -> gameplay-world configure -> action-map bind -> `OnBeginPlay`) | `Editor/Include/Genesis/Editor/EditorApp.h` / `Engine/Gameplay/Include/Genesis/Gameplay/GameplayWorld.h` | `Editor/Private/EditorApp.cpp` / `Engine/Gameplay/Private/GameplayWorld.cpp` |
| Gameplay Ability Authoring + Runtime Registration (Ability/Tag components, inspector editing, play-mode subsystem registration) | `Engine/Gameplay/Include/Genesis/Gameplay/AbilitySystem.h` / `Engine/Gameplay/Include/Genesis/Gameplay/GameplayComponents.h` | `Editor/Private/EditorApp.cpp` / `Editor/Private/Panels/InspectorPanel.cpp` / `Engine/Scene/Private/SceneSerializer.cpp` |
| Entity Naming Utility | `Editor/Include/Genesis/Editor/EntityNaming.h` | `Editor/Private/EntityNaming.cpp` |
| Editor State | `Editor/Include/Genesis/Editor/EditorState.h` | `Editor/Private/EditorState.cpp` |
| Gizmos | `Editor/Include/Genesis/Editor/Gizmos.h` | `Editor/Private/Gizmos.cpp` |
| Editor-only SubMesh Proxy Transforms | `Editor/Include/Genesis/Editor/SubMeshProxy.h` | `Editor/Private/SubMeshProxy.cpp` |
| Undo / Redo | `Editor/Include/Genesis/Editor/UndoRedo.h` | `Editor/Private/UndoRedo.cpp` |
| Component Add/Remove Commands | `Editor/Include/Genesis/Editor/UndoRedo.h` | `Editor/Private/UndoRedo.cpp` |
| Material File (.gmat) Editor Compatibility Wrappers | `Editor/Include/Genesis/Editor/MaterialFile.h` | `Editor/Private/MaterialFile.cpp` |
| Scene Menu Operations (New/Open/Save/Open Recent) | `Editor/Include/Genesis/Editor/EditorApp.h` | `Editor/Private/EditorApp.cpp` |
| Entity Main Menu (Create/Primitives/Lights/Skybox) | `Editor/Include/Genesis/Editor/EditorApp.h` | `Editor/Private/EditorApp.cpp` |
| Duplicate Action (Edit + Ctrl+D) | `Editor/Include/Genesis/Editor/EditorApp.h` | `Editor/Private/EditorApp.cpp` |
| Native OS File Dialog Bridge (Open/Save/Import) | `Editor/Include/Genesis/Editor/EditorApp.h` | `Editor/Private/EditorApp.cpp` |
| Overlay Presented FPS + Uncapped FPS + Real Draw Calls + Batch Metrics | `Editor/Include/Genesis/Editor/EditorApp.h` | `Editor/Private/EditorApp.cpp` |
| Editor Scene Frustum Culling (settings-driven conservative per-submesh test) | `Engine/Scene/Include/Genesis/Scene/RenderSettingsComponent.h` / `Engine/Core/Include/Genesis/Core/Math/Frustum.h` | `Editor/Private/EditorApp.cpp` |
| Entry Point | — | `Editor/Private/Main.cpp` |
| Editor Icon Manager (asset/browser fallback icons) | `Editor/Include/Genesis/Editor/EditorIconManager.h` | `Editor/Private/EditorIconManager.cpp` |
| Editor Preview Renderer (cached material sphere previews) | `Editor/Include/Genesis/Editor/PreviewRenderer.h` | `Editor/Private/PreviewRenderer.cpp` |

### Editor Panels
| Panel | Header | Source |
|-------|--------|--------|
| Asset Browser | `Editor/Include/Genesis/Editor/Panels/AssetBrowserPanel.h` | `Editor/Private/Panels/AssetBrowserPanel.cpp` |
| Asset Browser Rename (file/folder) | `Editor/Include/Genesis/Editor/Panels/AssetBrowserPanel.h` | `Editor/Private/Panels/AssetBrowserPanel.cpp` |
| Asset Browser Animator Source Workflow (`Create -> Animator`, `.ganimator` type mapping, double-click open Animation System request) | `Editor/Include/Genesis/Editor/Panels/AssetBrowserPanel.h` | `Editor/Private/Panels/AssetBrowserPanel.cpp` / `Editor/Private/EditorApp.cpp` |
| Animation System Standalone Animator Source Mode (open/edit/save `.ganimator` without selected entity dependency) | `Editor/Include/Genesis/Editor/Panels/AnimationGraphPanel.h` / `Engine/Scene/Include/Genesis/Scene/AnimatorSource.h` | `Editor/Private/Panels/AnimationGraphPanel.cpp` / `Editor/Private/EditorApp.cpp` / `Engine/Scene/Private/AnimatorSource.cpp` |
| Scene Save -> Linked Animator Source Persistence (`controllerAssetId` resolves to `.ganimator` and writes authored graph/parameters) | `Editor/Include/Genesis/Editor/EditorApp.h` / `Engine/Scene/Include/Genesis/Scene/AnimatorSource.h` | `Editor/Private/EditorApp.cpp` / `Engine/Scene/Private/AnimatorSource.cpp` |
| Console | `Editor/Include/Genesis/Editor/Panels/ConsolePanel.h` | `Editor/Private/Panels/ConsolePanel.cpp` |
| Profiler (CPU/GPU + collapsible Post Processing/Editor groups) | `Editor/Include/Genesis/Editor/Panels/ProfilerPanel.h` | `Editor/Private/Panels/ProfilerPanel.cpp` |
| Profiler Render FPS + Frame Pacing Section | `Editor/Include/Genesis/Editor/Panels/ProfilerPanel.h` | `Editor/Private/Panels/ProfilerPanel.cpp` |
| Hierarchy | `Editor/Include/Genesis/Editor/Panels/HierarchyPanel.h` | `Editor/Private/Panels/HierarchyPanel.cpp` |
| Hierarchy Mesh SubMesh Virtual Rows (reads .gena submesh names/count) | `Editor/Include/Genesis/Editor/Panels/HierarchyPanel.h` | `Editor/Private/Panels/HierarchyPanel.cpp` |
| Hierarchy SubMesh Selection State (entity + submesh index) | `Editor/Include/Genesis/Editor/EditorState.h` | `Editor/Private/Panels/HierarchyPanel.cpp` / `EditorApp.cpp` |
| Hierarchy Name Increment (duplicate labels) | `Editor/Include/Genesis/Editor/Panels/HierarchyPanel.h` | `Editor/Private/Panels/HierarchyPanel.cpp` |
| Import Settings | `Editor/Include/Genesis/Editor/Panels/ImportSettingsPanel.h` | `Editor/Private/Panels/ImportSettingsPanel.cpp` |
| Import Settings Mesh Extraction + Collision Generation Toggles | `Editor/Include/Genesis/Editor/Panels/ImportSettingsPanel.h` | `Editor/Private/Panels/ImportSettingsPanel.cpp` |
| Inspector | `Editor/Include/Genesis/Editor/Panels/InspectorPanel.h` | `Editor/Private/Panels/InspectorPanel.cpp` |
| Animator State Machine | `Editor/Include/Genesis/Editor/Panels/AnimatorStateMachinePanel.h` | `Editor/Private/Panels/AnimatorStateMachinePanel.cpp` |
| Animator Blend Tree | `Editor/Include/Genesis/Editor/Panels/AnimatorBlendTreePanel.h` | `Editor/Private/Panels/AnimatorBlendTreePanel.cpp` |
| Animation Graph | `Editor/Include/Genesis/Editor/Panels/AnimationGraphPanel.h` | `Editor/Private/Panels/AnimationGraphPanel.cpp` |
| Flow Graph / Flow Script | `Engine/Scene/Include/Genesis/Scene/NodeGraph.h` / `Engine/Scene/Include/Genesis/Scene/FlowScriptGraph.h` / `Engine/Scene/Include/Genesis/Scene/VisualScriptComponent.h` / `Engine/Runtime/Include/Genesis/Runtime/VisualScriptSystem.h` / `Editor/Include/Genesis/Editor/Panels/FlowGraphPanel.h` / `Editor/Include/Genesis/Editor/Graph/UniversalGraphEditor.h` / `Editor/Include/Genesis/Editor/VisualScript/NodeRegistry.h` | `Engine/Scene/Private/NodeGraph.cpp` / `Engine/Scene/Private/FlowScriptGraph.cpp` / `Engine/Scene/Private/FlowScriptGraphIO.cpp` / `Engine/Runtime/Private/VisualScriptSystem.cpp` / `Engine/Scene/Private/SceneSerializer.cpp` / `Editor/Private/Panels/FlowGraphPanel.cpp` / `Editor/Private/Graph/UniversalGraphEditor.cpp` / `Editor/Private/VisualScript/NodeRegistry.cpp` / `Editor/Private/Panels/InspectorPanel.cpp` |
| Inspector Built-in Asset Picker Dialog (Mesh/Material) | `Editor/Include/Genesis/Editor/Panels/InspectorPanel.h` | `Editor/Private/Panels/InspectorPanel.cpp` |
| Inspector Mesh Materials Slot Tree | `Editor/Include/Genesis/Editor/Panels/InspectorPanel.h` | `Editor/Private/Panels/InspectorPanel.cpp` |
| Inspector Per-Slot Material Assignment | `Editor/Include/Genesis/Editor/Panels/InspectorPanel.h` | `Editor/Private/Panels/InspectorPanel.cpp` |
| Inspector Material Slot Add/Delete + Per-Slot Edit | `Editor/Include/Genesis/Editor/Panels/InspectorPanel.h` | `Editor/Private/Panels/InspectorPanel.cpp` |
| Inspector SubMesh Selection -> Material Slot Focus | `Editor/Include/Genesis/Editor/Panels/InspectorPanel.h` / `EditorState.h` | `Editor/Private/Panels/InspectorPanel.cpp` |
| Inspector Slot Edit -> Selected Entity Material Editor Mode | `Editor/Include/Genesis/Editor/Panels/InspectorPanel.h` / `MaterialEditorPanel.h` | `Editor/Private/Panels/InspectorPanel.cpp` / `MaterialEditorPanel.cpp` |
| Material Editor | `Editor/Include/Genesis/Editor/Panels/MaterialEditorPanel.h` | `Editor/Private/Panels/MaterialEditorPanel.cpp` |
| Material Editor (top subpanels: Texture Maps / Settings / Custom; Lit/Unlit/Translucent, alpha mode/cutoff, roughness/metallic/specular, UV repeat/wrap + tiling/offset + scroll/rotation, Albedo/Normal/Emissive maps + normal intensity, wind controls) | `Editor/Include/Genesis/Editor/Panels/MaterialEditorPanel.h` | `Editor/Private/Panels/MaterialEditorPanel.cpp` |
| Render Settings | `Editor/Include/Genesis/Editor/Panels/RenderSettingsPanel.h` | `Editor/Private/Panels/RenderSettingsPanel.cpp` |
| Post Process Settings | `Editor/Include/Genesis/Editor/Panels/PostProcessSettingsPanel.h` | `Editor/Private/Panels/PostProcessSettingsPanel.cpp` |
| Post Process Settings — Bloom (threshold/intensity UI + persistence) | `Editor/Include/Genesis/Editor/Panels/PostProcessSettingsPanel.h` / `Engine/Scene/Include/Genesis/Scene/PostProcessSettingsComponent.h` | `Editor/Private/Panels/PostProcessSettingsPanel.cpp` / `Engine/Scene/Private/SceneSerializer.cpp` |
| Render/PostProcess Scene Persistence (scene-local, with default entity backfill for legacy scenes) | `Engine/Scene/Include/Genesis/Scene/RenderSettingsComponent.h` / `Engine/Scene/Include/Genesis/Scene/PostProcessSettingsComponent.h` | `Engine/Scene/Private/SceneSerializer.cpp` / `Engine/Runtime/Private/ModuleManager.cpp` / `Editor/Private/EditorApp.cpp` |
| Inspector Add/Remove Component UI | `Editor/Include/Genesis/Editor/Panels/InspectorPanel.h` | `Editor/Private/Panels/InspectorPanel.cpp` |
| Inspector Directional/Point/Spot Light Editing + Light Component Undo/Redo Commands | `Editor/Include/Genesis/Editor/Panels/InspectorPanel.h` / `Editor/Include/Genesis/Editor/UndoRedo.h` | `Editor/Private/Panels/InspectorPanel.cpp` / `Editor/Private/UndoRedo.cpp` |
| Inspector Skybox Editing (Gradient/Cubemap + ambient fallback) | `Editor/Include/Genesis/Editor/Panels/InspectorPanel.h` / `Engine/Scene/Include/Genesis/Scene/LightComponent.h` | `Editor/Private/Panels/InspectorPanel.cpp` / `Editor/Private/UndoRedo.cpp` |
| Viewport | `Editor/Include/Genesis/Editor/Panels/ViewportPanel.h` | `Editor/Private/Panels/ViewportPanel.cpp` |
| Viewport Tools Subpanels (pivot/center mode, local/global space, grid toggle, snap toggle/increments, move/rotate/scale tool buttons) | `Editor/Include/Genesis/Editor/Panels/ViewportPanel.h` / `Editor/Include/Genesis/Editor/EditorState.h` / `Editor/Include/Genesis/Editor/Gizmos.h` | `Editor/Private/Panels/ViewportPanel.cpp` / `Editor/Private/Gizmos.cpp` |
| Viewport GPU ID Picking + Drag Box Selection | `Editor/Include/Genesis/Editor/Panels/ViewportPanel.h` / `Editor/Include/Genesis/Editor/EditorSelectionSystem.h` | `Editor/Private/Panels/ViewportPanel.cpp` / `Editor/Private/EditorSelectionSystem.cpp` / `Editor/Private/EditorApp.cpp` |
| Viewport SubMesh Picking (AABB from mesh submesh bounds) | `Editor/Include/Genesis/Editor/Panels/ViewportPanel.h` | `Editor/Private/Panels/ViewportPanel.cpp` |
| Viewport SubMesh Proxy Manipulation (editor-only TRS + raster-only override) | `Editor/Include/Genesis/Editor/SubMeshProxy.h` / `ViewportPanel.h` | `Editor/Private/SubMeshProxy.cpp` / `EditorApp.cpp` / `ViewportPanel.cpp` / `Gizmos.cpp` |
| Viewport Selection Overlay (drag rectangle / debug projected AABBs) | `Editor/Include/Genesis/Editor/Panels/ViewportPanel.h` / `EditorPreferences.h` | `Editor/Private/Panels/ViewportPanel.cpp` / `EditorPreferences.cpp` |
| View Menu Debug Views Tree (collapsible buffer previews for scene/depth/GBuffer/SSAO/selection buffers plus terrain Wireframe/Edged Faces modes) | `Editor/Include/Genesis/Editor/EditorApp.h` / `Engine/Renderer/Include/Genesis/Renderer/Renderer.h` | `Editor/Private/EditorApp.cpp` / `Editor/Private/Panels/ViewportPanel.cpp` / `Engine/Renderer/Private/Vulkan/Renderer.cpp` |
| Viewport Camera Aspect Sync (panel-sized projection) | `Editor/Include/Genesis/Editor/Panels/ViewportPanel.h` | `Editor/Private/Panels/ViewportPanel.cpp` |
| Asset Browser Native Import Action | `Editor/Include/Genesis/Editor/Panels/AssetBrowserPanel.h` | `Editor/Private/Panels/AssetBrowserPanel.cpp` |
| Asset Browser Visual Previews (default icons + texture thumbnails + material previews) | `Editor/Include/Genesis/Editor/Panels/AssetBrowserPanel.h` | `Editor/Private/Panels/AssetBrowserPanel.cpp` / `Editor/Private/EditorIconManager.cpp` / `Editor/Private/PreviewRenderer.cpp` |

---

## Tools

### Genesis Importer
| Feature | Source |
|---------|--------|
| Importer Entry Point | `Tools/GenesisImporter/Main.cpp` |
| Mesh Import: Submesh Merge + Material Slot/.gmat + Texture Auto-Import | `Tools/GenesisImporter/Main.cpp` |
| Mesh Import: Per-Submesh Bounds Serialization (`GenaMeshSubMeshEx`) | `Tools/GenesisImporter/Main.cpp` |
| Mesh Import: Per-Submesh Authored Name Serialization (`GenaMeshSubMeshNamedEx`) | `Tools/GenesisImporter/Main.cpp` |
| Mesh/Animation Import: Standalone Skeleton Asset Export (`*_skeleton.gena`) | `Tools/GenesisImporter/Main.cpp` |
| Embedded Texture Extraction (`*N` material refs) | `Tools/GenesisImporter/Main.cpp` |
| Extracted Folder Output (`<mesh>_extracted`) + Extract Flags | `Tools/GenesisImporter/Main.cpp` |

---

## Shaders

All compiled SPIR-V shaders live in `Shaders/`.

| Shader | Vertex | Fragment |
|--------|--------|----------|
| Bindless (main geometry) | `Shaders/Bindless.vert.spv` | `Shaders/Bindless.frag.spv` |
| LightingPass (debug-friendly lighting fragment) | `Shaders/Bindless.vert.spv` | `Shaders/LightingPass.frag.spv` |
| Terrain (dedicated terrain draw path) | `Shaders/Terrain.vert.spv` | `Shaders/Terrain.frag.spv` |
| Shadow | `Shaders/Shadow.vert.spv` | `Shaders/Shadow.frag.spv` |
| Triangle (debug / minimal) | `Shaders/Triangle.vert.spv` | `Shaders/Triangle.frag.spv` |

### RT Shadow Shaders (compute)
| Shader | Path |
|--------|------|
| RTShadow.comp.glsl | `Engine/Renderer/Shaders/RTShadow.comp.glsl` |
| ShadowTemporalAccum.comp.glsl | `Engine/Renderer/Shaders/ShadowTemporalAccum.comp.glsl` |
| ShadowSpatialDenoise.comp.glsl | `Engine/Renderer/Shaders/ShadowSpatialDenoise.comp.glsl` |
| ShadowUpscale.comp.glsl | `Engine/Renderer/Shaders/ShadowUpscale.comp.glsl` |

### Bloom (fullscreen fragment)
| Shader | Path |
|--------|------|
| BloomExtract.frag.glsl | `Engine/Renderer/Shaders/BloomExtract.frag.glsl` |
| BloomComposite.frag.glsl | `Engine/Renderer/Shaders/BloomComposite.frag.glsl` |


---

## Build & CMake

| File | Purpose |
|------|---------|
| `CMakeLists.txt` | Root build definition |
| `Engine/CMakeLists.txt` | Engine library targets |
| `Editor/CMakeLists.txt` | GenesisEditor executable |
| `Tools/CMakeLists.txt` | Tools (Importer) executable |
| `cmake/GenesisConfig.cmake` | Package config for downstream consumers |
| `cmake/GenesisModule.cmake` | CMake module helpers |
