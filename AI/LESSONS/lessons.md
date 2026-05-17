# Genesis Lessons

Use this file as retrieval-based memory for bugs and regressions.
Do not inject the whole file permanently if it becomes large.
Retrieve only relevant entries for the touched system.

## Entry Format

```md
❌ WRONG:
<what caused the issue>

✅ CORRECT:
<correct behavior>

RULE:
<permanent rule to prevent this>
```

## Entries

<!-- Add new lessons below. -->

### Scene Persistence - OpenScene InvalidFormat Regression Guard

❌ WRONG:
Changing serialized scene token layouts (field order/count/meaning) without keeping save/load token contracts synchronized and backward-compatible, so Editor scene open fails with `SceneSerializerError::InvalidFormat` (`error=3`) on authored `.gscene` files.

✅ CORRECT:
When modifying any scene token payload (for example `TFP`, `TFT`, `E`, terrain/foliage records), update writer and parser in the same change, preserve backward compatibility for existing scene files (or version-gate the new layout), and validate by reopening at least one pre-change scene plus one newly saved scene.

RULE:
Scene token contract changes must be atomic and compatibility-checked: update save+load together, keep legacy parse path (or explicit version gate), and always run an open-scene roundtrip check before completion.
