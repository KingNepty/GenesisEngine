## Genesis — Engine Context

### 🚫 NON-NEGOTIABLE RULES (DO NOT BREAK)

These rules exist because violating them previously caused bugs or regressions.
They MUST be followed at all times.

#### Vulkan / Rendering

* Swapchain MUST ONLY be recreated when:

  * Window resize
  * `VK_ERROR_OUT_OF_DATE_KHR`
* ❌ NEVER recreate swapchain every frame
* Command buffers are RESET, not destroyed per frame
* Fences MUST be waited before reuse
* Descriptor pools MUST NOT be recreated per frame

#### Memory / Lifetime

* ❌ No per-frame allocation of persistent resources
* Resource lifetimes must be explicit and deterministic0

#### Architecture

* Game code MUST NOT modify engine internals
* Engine modules MUST respect strict layered architecture:

  * foundation → core → high-level → editor → games
* ❌ No cross-layer dependencies
* Engine features belong in `Engine/`, not in game code unless truly game-specific

#### Regression Prevention

* ❌ NEVER reintroduce a previously fixed bug
* ALWAYS check `tasks/lessons.md` before modifying related systems

---

## ⚠️ FRAGILE SYSTEMS (HANDLE WITH EXTREME CARE)

These systems are easy to break and require strict discipline:

* Swapchain & presentation
* Synchronization (fences, semaphores)
* Descriptor allocation
* Command buffer lifecycle

Rules when modifying:

* ❌ Do NOT refactor blindly
* ❌ Do NOT simplify without understanding constraints
* ✅ Cross-check `tasks/lessons.md`
* ✅ Preserve existing invariants

---

## 🧠 WHAT THIS PROJECT IS

Genesis is a **Vulkan-first**, modular **C++ game engine** (editor + runtime).

Architecture is STRICTLY layered:

* foundation
* core systems (ECS, renderer, assets, jobs, etc.)
* high-level systems (scene, physics, gameplay)
* editor
* games (consume engine via public API ONLY)

---

## 📦 WHERE CODE GOES

* Engine features → appropriate `Engine/` module
* Game-specific logic → `Editor/Games/...`
* ❌ Do NOT patch engine behavior from game code

If unsure:
→ choose the most reusable, lowest valid layer

---

## 📚 SOURCE OF TRUTH (MUST STAY UPDATED)

* `Docs/ARCHITECTURE.md`
* `Docs/FEATURE_LOCATIONS.md`
* `Docs/RT_SHADOWS_ARCHITECTURE.md`
* `Docs/IMPLEMENTED_FEATURES.md` (if present)

Any architectural or feature change MUST update these.

---

## 🧪 0. VERIFICATION (MANDATORY BEFORE ANY WORK)

Before starting:

* Read `tasks/lessons.md` for similar past issues
* Identify if system is in ⚠️ FRAGILE SYSTEMS
* Explicitly verify:

  * This change does NOT violate NON-NEGOTIABLE RULES
  * This does NOT reintroduce a known bug

If unclear → STOP and clarify

---

## 🧭 1. PLAN MODE (DEFAULT)

Use plan mode for ANY non-trivial task:

* Write plan in `tasks/todo.md`
* Break into clear, checkable steps
* Include verification steps in plan

If something goes wrong:
→ STOP and re-plan immediately

---

## 🧩 2. SUBAGENT STRATEGY

Use subagents to:

* Explore code
* Analyze bugs
* Test hypotheses

Rules:

* One task per subagent
* Keep tasks focused
* Use parallel analysis for complex problems

---

## 🔁 3. SELF-IMPROVEMENT LOOP

After ANY correction:

Update `tasks/lessons.md` using this format:

```
❌ WRONG:
<what caused the issue>

✅ CORRECT:
<correct behavior>

RULE:
<permanent rule to prevent this>
```

Goal:
→ eliminate entire classes of bugs permanently

---

## ✅ 4. VERIFICATION BEFORE COMPLETION

Before marking task done:

* Prove the fix works (not assumed)
* Compare behavior before vs after
* Check logs, validation layers, and outputs

Ask:
→ "Would a staff engineer approve this?"

---

## 🧠 5. DEMAND ELEGANCE (BALANCED)

For non-trivial work:

* Ask: "Is there a simpler, more correct design?"
* If solution feels hacky → redesign

BUT:

* ❌ Do NOT over-engineer simple fixes

---

## 🔧 6. AUTONOMOUS BUG FIXING

When given a bug:

* Identify root cause
* Use logs / validation / failures
* Fix directly without unnecessary questions

No temporary fixes allowed.

---

## 📋 TASK MANAGEMENT

1. Plan → write to `tasks/todo.md`
2. Verify plan before coding
3. Track progress (checkboxes)
4. Explain changes at each step
5. Add review section after completion
6. Update `tasks/lessons.md`

---

## ✅ REGRESSION CHECKLIST (MANDATORY)

Before completing ANY task:

* [ ] Did I reintroduce a known bug?
* [ ] Did I violate any NON-NEGOTIABLE RULE?
* [ ] Did I change behavior outside task scope?
* [ ] Are Vulkan lifetimes and sync still correct?
* [ ] Would validation layers pass?

If ANY answer is uncertain → NOT DONE

---

## 🎯 CORE PRINCIPLES

* Simplicity is required — but NEVER at the cost of correctness
* Fix root causes, not symptoms
* Keep changes minimal, but fully correct
* Maintain senior-level engineering standards at all times
* Add useful comments when they improve understanding of engine architecture, ownership, rendering/UI contracts, or tweak-heavy ImGui styling values such as colors, spacing, and sizes

### Editor Panel Readability Rule

When a panel accumulates many independent feature groups, organize them with collapsible trees/headers so users can focus on one area at a time.
