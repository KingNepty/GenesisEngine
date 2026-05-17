# Terrain System Context

Use this file for terrain creation, painting, layer weightmaps, terrain materials, grass/foliage placement, and terrain rendering integration.

## Terrain Rules

- Terrain functionality should live in the appropriate engine module unless it is truly game-specific.
- Terrain painting must update both CPU-side data and GPU-visible rendering state when required.
- Weightmap updates must be reflected by the terrain material/shader path.
- Terrain layer behavior must not be hardcoded for only the first layers.

## Painting / Layers

When working on terrain painting:

- Verify selected layer index handling.
- Verify weightmap channel/layer mapping.
- Verify CPU data updates.
- Verify GPU texture/upload updates.
- Verify material/shader sampling logic.
- Verify visual result in the editor viewport.

## Grass / Foliage

For grass and foliage:

- Prefer patch/cluster-based spawning around the player or camera.
- Avoid spawning every blade as a unique heavy object.
- Use instancing/GPU-friendly batching where possible.
- Spawn rules should account for terrain layer, height, slope, density, and masks.

## Verification

- Compare expected layer paint result vs actual viewport result.
- Check that all supported layers render correctly.
- Check performance before and after terrain creation/loading.
- Ensure terrain changes do not violate renderer/Vulkan rules.
