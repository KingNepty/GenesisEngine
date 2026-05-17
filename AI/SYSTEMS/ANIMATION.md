# Animation System Context

Use this file for animator components, animation graphs, state machines, blend trees, clips, transitions, and editor graph UI.

## Project Direction

Genesis uses `.ganimator` files for animator data.
The animation system should support a proper node-based graph model with an output pose node.

## Naming Rules

- Do not use feature names copied from other engines.
- Avoid names like Blueprint or other engine-specific branding.
- Prefer Genesis-specific, neutral terminology.

## Graph Rules

- New animator graphs should start with an output pose concept.
- State machines may exist as nodes that open into their own graph.
- Users should be able to return from nested graphs to the parent graph.
- Graph UI should be stable, readable, and not depend on fragile temporary node behavior.

## Editor Rules

- Animation graph editing belongs in editor tooling.
- Runtime animation evaluation must not depend on editor-only UI.
- Keep serialized graph data separate from immediate-mode UI state.

## Verification

- Verify graph creation.
- Verify node selection/movement.
- Verify nested graph navigation.
- Verify save/load of `.ganimator` files.
- Verify runtime evaluation still works.
