# Genesis Engine Rules

See Docs/ARCHITECTURE.md.
See Docs/ENGINE_RULES.md.
See Docs/RENDERING_RULES.md.
See Docs/STYLE_GUIDE.md.
See Docs/RT_SHADOWS_ARCHITECTURE.md.
These invariants MUST NOT be broken.
If you need to locate some features, use Docs/FEATURE_LOCATIONS.md. If you add new features, update the file with the newer features and put their locations.
If you add/change some architectures, update the correct file with the features you have changed/added.

# 🤖 AI Tooling Rules (Copilot / ChatGPT)

When implementing features:

1. Analyze existing implementation first.
2. Follow architecture invariants strictly.
3. Assume core systems already exist.
4. Provide efficient and performant minimal change sets. Only provide stronger ones if requested.
5. Never rewrite large systems unless explicitly requested.
6. Always build the project to detect if we got any building errors.

If a requested change violates architecture invariants:
→ Explain shortly why before implementing.