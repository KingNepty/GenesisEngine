# Genesis Editor - Inspector and Rendering UI Roadmap

> Version: 1.0.0  
> Status: Planned  
> Last Updated: 2026-03-02

---

## 1. Scope

This roadmap covers the following editor enhancements:

1. Inspector panel support for Add Component and Remove Component.
2. New Material Editor panel with core material values:
   - Type (Lit, Unlit)
   - Roughness
   - Specular
   - Metallic
   - Alpha Type (Opaque, Masked, Transparent)
3. New Post Process Settings panel (scene-level), initially focused on settings plumbing for:
   - SSAO
   - Fog
4. New Render Settings panel (scene-level), editable per scene, for:
   - Frustum culling enable/disable
   - Occlusion culling enable/disable

This plan is implementation-focused and constrained by `ARCHITECTURE.md`, `ENGINE_RULES.md`, and `STYLE_GUIDE.md`.

---

## 2. Current State Summary

- Inspector currently draws existing components only (`Transform`, `Primitive`, `DirectionalLight`, `Camera`) and has no generic add/remove flow.
- Runtime render submission currently hardcodes draw material values (`baseColor = Vec4::One()`, `textureIndex = 0`) in `Engine/Runtime/Private/MainLoop.cpp`.
- No existing editor panels for Material Editor, Post Process Settings, or Render Settings.
- Scene serialization already supports current core components and provides the path to extend scene-persistent settings.

---

## 3. Architecture Constraints (Must Hold)

1. Keep layering strict:
   - New editor panels live in `Editor/`.
   - Scene and rendering settings data live in `Engine/Scene/` (or Runtime-owned scene config), not editor-only state.
2. Renderer remains ECS-agnostic (R-ARCH-06):
   - Flow stays ECS -> Runtime extraction -> Renderer.
3. No hidden globals/singletons (R-ARCH-01, R-ARCH-02).
4. Scene-level settings must be serialized with the scene and restored on load.
5. All new types and APIs follow naming, include order, and formatting rules from `STYLE_GUIDE.md`.

---

## 4. Target Data Model

## 4.1 Material Data

Add scene component for entity material authoring:

- `Engine/Scene/Include/Genesis/Scene/MaterialComponent.h`
- `Engine/Scene/Private/` integration where needed

Suggested fields (v1):

- `MaterialType materialType` (`Lit`, `Unlit`)
- `f32 roughness` in [0,1]
- `f32 specular` in [0,1]
- `f32 metallic` in [0,1]
- `AlphaMode alphaMode` (`Opaque`, `Masked`, `Transparent`)
- `f32 alphaCutoff` (used when `Masked`)
- Optional `Asset::AssetID materialAssetId` for future imported materials

## 4.2 Scene-Level Render and Post-Process Settings

Represent scene-level settings with explicit ECS components on a dedicated scene settings entity (recommended for minimal disruption and serializer reuse):

- `RenderSettingsComponent`
  - `bool enableFrustumCulling`
  - `bool enableOcclusionCulling`
- `PostProcessSettingsComponent`
  - `bool enableSSAO`
  - `f32 ssaoRadius`
  - `f32 ssaoBias`
  - `bool enableFog`
  - `Vec3 fogColor`
  - `f32 fogDensity`

Notes:

- Keep this as data-only POD style.
- Runtime reads these components and decides behavior; renderer receives final prepared data only.

---

## 5. Phased Implementation Plan

## Phase A - Inspector Add/Remove Component Foundation

Goal: Enable adding and removing supported components from Inspector safely.

Tasks:

1. Extend `InspectorPanel` with an Add Component UI:
   - Show only components not already present on selected entity.
   - First supported set: `PrimitiveComponent`, `DirectionalLightComponent`, `CameraComponent`, `MaterialComponent`.
2. Add Remove Component UI per removable component section.
3. Enforce protected components policy:
   - `TransformComponent` non-removable (or guarded by explicit policy).
4. Integrate undo/redo commands for add/remove component operations.
5. Add clear user feedback in Console logs (ASCII only).

Primary files:

- `Editor/Include/Genesis/Editor/Panels/InspectorPanel.h`
- `Editor/Private/Panels/InspectorPanel.cpp`
- `Editor/Include/Genesis/Editor/UndoRedo.h`
- `Editor/Private/UndoRedo.cpp`

Acceptance criteria:

- User can add/remove supported components from Inspector.
- Undo/redo restores exact component presence and values.
- No crash when removing currently expanded component sections.

---

## Phase B - Material Authoring Path (Data -> Runtime -> UI)

Goal: Make material values editable and consumed by runtime submission.

Tasks:

1. Add `MaterialComponent` in Scene module and register it in ECS/scene bootstrap paths.
2. Extend scene serialization/deserialization to persist `MaterialComponent`.
3. Update runtime draw extraction:
   - Read `MaterialComponent` when present.
   - Map values into draw submission instead of hardcoded defaults.
4. Keep fallback behavior when `MaterialComponent` is absent.
5. Add Material Editor panel:
   - Editable controls for type, roughness, specular, metallic, alpha mode.
   - Bind editing to selected entity material component.

Primary files:

- `Engine/Scene/Include/Genesis/Scene/MaterialComponent.h` (new)
- `Engine/Scene/Private/SceneSerializer.cpp`
- `Engine/Runtime/Private/MainLoop.cpp`
- `Editor/Include/Genesis/Editor/Panels/MaterialEditorPanel.h` (new)
- `Editor/Private/Panels/MaterialEditorPanel.cpp` (new)
- `Editor/Include/Genesis/Editor/EditorApp.h`
- `Editor/Private/EditorApp.cpp`
- `Editor/CMakeLists.txt`
- `Engine/Scene/CMakeLists.txt`

Acceptance criteria:

- Material values survive save/load.
- Editing material values changes rendered output where applicable.
- Existing scenes without material data continue to load and render.

---

## Phase C - Scene-Level Render Settings Panel

Goal: Per-scene toggles for frustum and occlusion culling.

Tasks:

1. Add `RenderSettingsComponent` and ensure scene settings entity exists during scene init/load.
2. Serialize/deserialize render settings.
3. Add Render Settings panel UI with culling toggles.
4. Runtime integration:
   - Gate frustum culling logic by `enableFrustumCulling`.
   - Keep occlusion toggle as stored setting; if occlusion pipeline is not yet implemented, treat as config-only with no runtime effect.

Primary files:

- `Engine/Scene/Include/Genesis/Scene/RenderSettingsComponent.h` (new)
- `Engine/Scene/Private/SceneSerializer.cpp`
- `Engine/Runtime/Private/MainLoop.cpp` (or dedicated culling pass owner)
- `Editor/Include/Genesis/Editor/Panels/RenderSettingsPanel.h` (new)
- `Editor/Private/Panels/RenderSettingsPanel.cpp` (new)
- `Editor/Include/Genesis/Editor/EditorApp.h`
- `Editor/Private/EditorApp.cpp`
- `Editor/CMakeLists.txt`

Acceptance criteria:

- Render settings are editable, scene-persistent, and restored correctly.
- Frustum culling toggle has observable runtime behavior.
- Occlusion culling toggle is persisted and visible (feature-complete behavior can be deferred).

---

## Phase D - Post Process Settings Panel (Future-Ready)

Goal: Scene-owned post-process settings with editor controls and safe runtime hooks.

Tasks:

1. Add `PostProcessSettingsComponent` and scene serialization support.
2. Add Post Process Settings panel UI for SSAO, fog, Exposure and Gamma parameters.
3. Runtime integration path:
   - Read settings in runtime/render prep.
   - Route settings to renderer only through Runtime bridge.
4. Where backend effects are incomplete, maintain settings as data and debug-visualization only.

Primary files:

- `Engine/Scene/Include/Genesis/Scene/PostProcessSettingsComponent.h` (new)
- `Engine/Scene/Private/SceneSerializer.cpp`
- `Engine/Runtime/Private/MainLoop.cpp` and/or `Engine/Runtime/Private/RenderPrepSystem.cpp`
- `Editor/Include/Genesis/Editor/Panels/PostProcessSettingsPanel.h` (new)
- `Editor/Private/Panels/PostProcessSettingsPanel.cpp` (new)
- `Editor/Include/Genesis/Editor/EditorApp.h`
- `Editor/Private/EditorApp.cpp`
- `Editor/CMakeLists.txt`

Acceptance criteria:

- SSAO/fog settings are editable and scene-persistent.
- No layer violations or renderer direct coupling to editor.
- Runtime remains stable when effects are toggled on/off.

---

## 6. Execution Order (Efficiency-First)

Recommended order:

1. Phase A first (unblocks component workflow).
2. Phase B second (material data path is foundational and already touches inspector/runtime/serialization).
3. Phase C third (render behavior toggles, lower complexity than full post process).
4. Phase D last (future-facing and likely to grow with renderer work).

Why this order:

- Maximizes immediate editor usability early.
- Reuses serializer and panel wiring patterns incrementally.
- Avoids parallel large refactors across Scene, Runtime, Renderer, and Editor.

---

## 7. Testing and Validation Checklist Per Phase

1. Build targets:
   - `GenesisEditor`
   - `Sandbox` (regression sanity)
2. Editor behavior:
   - Add/remove components repeatedly on multiple entities.
   - Save scene, reload, confirm data persistence.
3. Runtime behavior:
   - No regressions in startup, update, render loop.
   - No crashes when settings/components are missing.
4. Rules compliance:
   - ASCII-only runtime/editor logs.
   - No direct editor -> renderer bypasses.
   - No global mutable state introduced.

---

## 8. Risk Notes and Mitigations

1. Risk: Scene format breakage when adding new components.
   - Mitigation: Version-tolerant deserialize defaults for missing fields.
2. Risk: Undo/redo complexity for component lifetime operations.
   - Mitigation: Introduce dedicated command types (`AddComponentCommand`, `RemoveComponentCommand`) with full payload snapshots.
3. Risk: UI drift into editor-only state that is not scene-persistent.
   - Mitigation: Store authoritative settings in scene components, not panel-local variables.
4. Risk: Premature renderer coupling for future post-process features.
   - Mitigation: Keep Runtime bridge as single integration point.

---

## 9. Deliverables

When this roadmap is complete, editor users can:

- Add and remove supported components directly in Inspector.
- Edit entity material parameters from a dedicated Material Editor panel.
- Configure per-scene render toggles for culling in Render Settings panel.
- Configure per-scene post-process settings for SSAO/fog in Post Process Settings panel.

All features remain compliant with Genesis architecture, style, and mandatory engine rules.
