# Genesis AI Workflow

Use this file for non-trivial tasks, complex bug fixes, refactors, and feature implementation.

## 0. Verification Before Work

Before coding:

- Read relevant `tasks/lessons.md` entries.
- Identify whether the touched system is fragile.
- Verify the task does not violate core rules.
- Verify the task does not reintroduce a known bug.

If unclear, stop and clarify before changing code.

## 1. Plan Mode

For non-trivial work:

- Write the plan in `tasks/todo.md`.
- Break work into clear, checkable steps.
- Include verification steps.
- If the plan becomes wrong, stop and re-plan.

## 2. Focused Investigation

For complex tasks, split investigation by concern:

- code exploration
- bug reproduction
- hypothesis testing
- architecture review
- verification strategy

Keep each investigation focused.

## 3. Correction / Lessons Loop

After any correction, update `tasks/lessons.md` using this format:

```md
❌ WRONG:
<what caused the issue>

✅ CORRECT:
<correct behavior>

RULE:
<permanent rule to prevent this>
```

Goal: eliminate entire classes of bugs permanently.

## 4. Verification Before Completion

Before marking the task done:

- Prove the fix works; do not assume.
- Compare behavior before vs after.
- Check logs, validation layers, and visible outputs where relevant.
- Confirm the change stayed within task scope.

## 5. Review Section

At the end of a task, add a review section covering:

- What changed
- Why it changed
- How it was verified
- Remaining risks, if any

## 6. Regression Checklist

Before completion:

- [ ] Did I reintroduce a known bug?
- [ ] Did I violate any non-negotiable rule?
- [ ] Did I change behavior outside task scope?
- [ ] Are Vulkan lifetimes and synchronization still correct?
- [ ] Would validation layers pass?

If any answer is uncertain, the task is not done.
