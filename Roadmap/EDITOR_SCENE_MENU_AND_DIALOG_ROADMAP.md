# Editor Scene/Menu/Dialog Roadmap

## Scope
- Empty scene creation from `File -> New Scene`.
- Recent scene history via `File -> Open Recent`.
- New `Entity` main-menu entry with create options.
- `Edit -> Duplicate` for selected entity.
- Native OS dialogs for scene open/save/import actions.
- Built-in in-editor asset picker dialog for asset assignment workflows.
- Asset Browser import command using system file dialog.

## Milestone 1 — Menu & Scene Operations
- [x] Implement `New Scene` to clear the active registry to a truly empty scene.
- [x] Implement `Open Scene...` (native dialog) + scene load path.
- [x] Implement `Save Scene` / `Save Scene As...` (native dialog when needed).
- [x] Track current scene path in editor session.

## Milestone 2 — Open Recent Persistence
- [x] Add recent scenes persistence file in project root.
- [x] Populate `Open Recent` submenu from persisted entries.
- [x] Move opened/saved scene to top of recent list and cap history.
- [x] Add `Clear Recent` menu action.

## Milestone 3 — Entity Authoring UX
- [x] Add `Entity` tab to main menu bar.
- [x] Add `Create -> Empty`.
- [x] Add `Primitive Shapes` submenu (Cube/Plane/Sphere/Cylinder/Cone/Grid).
- [x] Add `Light Types` submenu (Directional/Point/Spot).
- [x] Add disabled placeholder entry for `Skybox (Future Implementation)`.

## Milestone 4 — Duplication Flow
- [x] Add `Edit -> Duplicate` action.
- [x] Add `Ctrl+D` shortcut.
- [x] Duplicate selected entity and supported components.

## Milestone 5 — File Dialog Strategy
- [x] Native OS file dialogs:
  - Scene open/save
  - Import assets (global file menu + asset browser)
- [x] Built-in in-editor dialog:
  - Mesh/material selection from project assets in Inspector.
- [ ] Extend built-in dialog coverage to texture assignment once texture-asset binding is exposed in editor UI.

## Milestone 6 — Follow-ups
- [ ] Add save-dirty prompts before destructive scene operations.
- [ ] Add duplicate-with-children option.
- [ ] Add optional pin/favorite recent scenes list.
- [ ] Add skybox creation flow after skybox runtime support lands.
