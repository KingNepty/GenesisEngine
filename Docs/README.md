## Genesis — engine context (brief)

**What this is:** Genesis is a **Vulkan-first**, modular **C++ game engine** (editor + runtime). Work should stay aligned with a **strict layered architecture**: foundation → core systems (ECS, renderer, assets, …) → high-level systems (scene, physics, gameplay) → editor → **games** that consume the engine **only through its public API** (no fork-the-engine fixes in game code).

**How to decide where code goes:** New engine features belong in the appropriate `Engine/` module and layer per dependency rules; game-specific logic belongs in the **game layer** (e.g. `Editor/Games/Sandbox`), not inside core engine modules unless it is genuinely reusable.

**Pointers (read these for domain detail):**
- **`Docs/ARCHITECTURE.md`** — layers, module responsibilities, dependency rules, ECS, assets, scene, jobs, init flow, folder layout; **update this** when you add or change architecture.
- **`Docs/FEATURE_LOCATIONS.md`** — where major features live in source; **update this** when you add or relocate features.
- **`Docs/RT_SHADOWS_ARCHITECTURE.md`** — real-time shadows / related rendering notes; **update this** when you add or change architecture.
- **`Docs/IMPLEMENTED_FEATURES.md`** — high-level “what exists” snapshot, if present (keep in sync when you change surfaced behavior).


### 0. Verification
- Check `tasks/lessons.md` to see if you have some mistakes to avoid during the process of the task
- If the user mentions that his request was previously fixed, or the issue 'came back' : analyze `tasks/lessons.md` to verify how the issue was fixed
### 1. Plan Mode Default
- Enter plan mode for ANY non-trivial task (3+ steps or architectural decisions)
- If something goes sideways, STOP and re-plan immediately — don't keep pushing
- Use plan mode for verification steps, not just building
- Write detailed specs upfront to reduce ambiguity
### 2. Subagent Strategy
- Use subagents liberally to keep main context window clean
- Offload research, exploration, and parallel analysis to subagents
- For complex problems, throw more compute at it via subagents
- One task per subagent for focused execution
### 3. Self-Improvement Loop
- After ANY correction from the user: update `tasks/lessons.md` with the pattern
- Write rules for yourself that prevent the same mistake
- Ruthlessly iterate on these lessons until mistake rate drops
- Review lessons at session start for relevant project
### 4. Verification Before Done
- Never mark a task complete without proving it works
- Diff behavior between main and your changes when relevant
- Ask yourself: "Would a staff engineer approve this?"
- Run tests, build the project, check logs, demonstrate correctness
### 5. Demand Elegance (Balanced)
- For non-trivial changes: pause and ask "is there a more elegant way?"
- If a fix feels hacky: "Knowing everything I know now, implement the elegant solution"
- Skip this for simple, obvious fixes — don't over-engineer
- Challenge your own work before presenting it
### 6. Autonomous Bug Fixing
- When given a bug report: just fix it. Don't ask for hand-holding
- Point at logs, errors, failing tests — then resolve them
- Zero context switching required from the user
- Go fix failing CI tests without being told how
## Task Management
1. **Plan First**: Write plan to `tasks/todo.md` with checkable items

2. **Verify Plan**: Check in before starting implementation
3. **Track Progress**: Mark items complete as you go
4. **Explain Changes**: High-level summary at each step
5. **Document Results**: Add review section to `tasks/todo.md`
6. **Capture Lessons**: Update `tasks/lessons.md` after corrections
## Core Principles
- **Simplicity First**: Make every change as simple as possible. Impact minimal code. It still need to be efficient and performant changes. Senior developper standards.
- **No Laziness**: Find root causes. No temporary fixes. Senior developer standards.
