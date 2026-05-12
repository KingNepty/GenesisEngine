---
description: "Use when editing Genesis animation, animator graphs, skeletal binding, transform editing, scene serialization, asset-driven animator workflows, or editor animation authoring panels. Covers regression-prone scene and animation contracts."
name: "Genesis Animation Scene And Serialization"
applyTo:
  - "Engine/Scene/**"
  - "Editor/Private/Panels/AnimationGraphPanel.cpp"
  - "Editor/Private/Panels/AnimatorBlendTreePanel.cpp"
  - "Editor/Private/Panels/AnimatorStateMachinePanel.cpp"
  - "Editor/Private/Panels/InspectorPanel.cpp"
  - "Editor/Private/Panels/AssetBrowserPanel.cpp"
  - "Editor/Private/EditorApp.cpp"
  - "Editor/Include/Genesis/Editor/Panels/AnimationGraphPanel.h"
  - "Editor/Include/Genesis/Editor/Panels/AnimatorBlendTreePanel.h"
  - "Editor/Include/Genesis/Editor/Panels/AnimatorStateMachinePanel.h"
  - "Editor/Include/Genesis/Editor/Panels/InspectorPanel.h"
  - "Editor/Include/Genesis/Editor/Panels/AssetBrowserPanel.h"
---

# Genesis Animation Scene And Serialization

- Read [Docs/README.md](../../Docs/README.md) first, then check [tasks/lessons.md](../../tasks/lessons.md) before changing animation, transforms, skeletal assets, asset-browser activation, or scene save/load.
- Preserve the existing contracts already documented in [tasks/lessons.md](../../tasks/lessons.md), especially:
  - cached Euler editing with quaternion-delta writes in Inspector
  - pre-simulation skeletal binding instead of render-only binding
  - mesh skeleton authority for skinning
  - `.ganimator` controller persistence on scene save
  - standalone animator asset editing without entity-selection dependency
  - graph canvas input ownership staying with nodes, not the background
- Keep animation authoring fused and graph-centric. Do not reintroduce detached tabs or duplicate create-state entry points outside the graph.
- When touching scene serialization, keep version gates synchronized and confirm new data round-trips through save and load.
- Engine-side scene and animation behavior belongs in `Engine/Scene/`; editor panels may author or visualize it, but should not own runtime rules.
- Validate with the narrowest relevant check:
  - rebuild `GenesisEditor` if editor panels, authoring flow, or serialization changed
  - compare authored asset or scene behavior before and after the change
  - check touched-file diagnostics
- Update the canonical docs when behavior changes:
  - [Docs/FEATURE_LOCATIONS.md](../../Docs/FEATURE_LOCATIONS.md)
  - [Docs/IMPLEMENTED_FEATURES.md](../../Docs/IMPLEMENTED_FEATURES.md) when user-visible capability changes
  - [tasks/lessons.md](../../tasks/lessons.md) after any confirmed regression fix