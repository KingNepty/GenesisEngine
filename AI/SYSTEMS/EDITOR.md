# Editor System Context

Use this file for editor panels, inspectors, graph editors, terrain tools, asset tools, and ImGui UI work.

## Editor Rules

- Editor code belongs in editor modules.
- Runtime systems must not depend on editor-only UI.
- Editor tools should call engine public APIs instead of patching internals directly.

## Panel Readability Rule

When a panel accumulates many independent feature groups, organize them with collapsible trees/headers so users can focus on one area at a time.

## ImGui / UI Guidelines

- Keep panels readable.
- Use clear grouping for independent controls.
- Add comments for tweak-heavy values such as colors, spacing, and sizes when they improve maintainability.
- Avoid large monolithic panels when controls can be grouped.

## Graph UI Guidelines

- Nodes should be visible, selectable, movable, and stable.
- Canvas panning/zooming should not break interaction.
- Serialized graph data should be separate from temporary UI state.

## Verification

- Verify UI behavior directly in the editor.
- Verify panels remain usable with many feature groups.
- Verify runtime code is not coupled to editor-only code.
