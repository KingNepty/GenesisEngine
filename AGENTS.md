# Genesis AI Agent Guide

This file is the routing layer for AI coding agents. Keep it minimal and defer to the repo docs for full detail.

## Start Here

- Read [Docs/README.md](Docs/README.md) before non-trivial work.
- Check [tasks/lessons.md](tasks/lessons.md) before touching any related subsystem. Do not reintroduce a previously fixed bug.
- Use [Docs/FEATURE_LOCATIONS.md](Docs/FEATURE_LOCATIONS.md) to find the owning code before editing.
- Treat the docs in `Docs/` as the source of truth. Link to them instead of copying them into new instructions or docs.

## Build And Validation

- Configure: `cmake -B build -G "Visual Studio 18 2026" -A x64`
- Build editor: `cmake --build build --config Debug --target GenesisEditor`
- Build sandbox: `cmake --build build --config Debug --target Sandbox`
- In VS Code, prefer the existing tasks: `CMake: configure`, `build-genesiseditor`, `build-sandbox`.
- Use the narrowest validation available for the files you changed. If you touch renderer or engine-wide code, rebuild the affected target before finishing.

## Non-Negotiable Constraints

- Preserve the strict layer model from [Docs/ARCHITECTURE.md](Docs/ARCHITECTURE.md): foundation -> core systems -> high-level systems -> editor -> games.
- Layer 2 engine modules must not depend on each other. Runtime owns composition.
- Engine features belong under `Engine/`. Do not patch engine behavior from game code unless the behavior is truly game-specific.
- Renderer code must stay ECS-agnostic. Runtime bridges ECS data into render submission.
- No global mutable state, no service locators, no hidden allocations in hot paths.
- In engine code, follow [Docs/ENGINE_RULES.md](Docs/ENGINE_RULES.md): C++20 only, no exceptions, no RTTI, no `std::string` or standard containers where engine containers are required.

## Fragile Systems

- Vulkan and rendering changes must preserve the contracts in [Docs/README.md](Docs/README.md) and [Docs/RENDERING_RULES.md](Docs/RENDERING_RULES.md).
- Never recreate the swapchain every frame. Only recreate on resize or `VK_ERROR_OUT_OF_DATE_KHR`.
- Command buffers are reset, not destroyed, per frame. Fences must be waited before reuse.
- Descriptor pools and other persistent GPU resources must not be recreated every frame.
- Animation, transform, scene serialization, and skeletal binding work is regression-prone. Read [tasks/lessons.md](tasks/lessons.md) first for those areas.

## Code Placement And Style

- Public module APIs live under `Include/Genesis/<Module>/`. Implementation stays under `Private/`.
- Follow [Docs/STYLE_GUIDE.md](Docs/STYLE_GUIDE.md): Allman braces, 4 spaces, PascalCase types and functions, `m_` member prefix, `GEN_` macros.
- Keep edits small and local. Fix root causes instead of adding workaround layers.
- Do not refactor fragile systems unless the task requires it and the governing invariants are clear.

## Documentation Updates

- If you change architecture or module ownership, update [Docs/ARCHITECTURE.md](Docs/ARCHITECTURE.md) and [Docs/FEATURE_LOCATIONS.md](Docs/FEATURE_LOCATIONS.md).
- If you change implemented behavior in a meaningful way, update [Docs/IMPLEMENTED_FEATURES.md](Docs/IMPLEMENTED_FEATURES.md) when relevant.
- After fixing a regression or subtle bug, add the lesson to [tasks/lessons.md](tasks/lessons.md) using the existing `WRONG / CORRECT / RULE` format.

## Working Pattern

- For non-trivial work, plan first and keep the plan in [tasks/todo.md](tasks/todo.md).
- Prefer focused local exploration over broad repo scans.
- After the first substantive edit, run one focused validation step before widening scope.