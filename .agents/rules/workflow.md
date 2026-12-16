# Workflow

- Before finishing a firmware change, and always before flashing: build cleanly with `/fw-build`
  (or `./scripts/build.sh`) and verify there are no new warnings or SRAM overflows. Report failures as they are.
- Dual-core changes (`apps/hello_dualcore` or shared LP/HP apps): verify both `hpcore` and `lpcore`.
- Git:
  - Never commit (or push, tag, amend) unless the user explicitly asks for that commit.
  - Keep changes clean in the working tree so they are ready to inspect or stage.
  - Commit messages must not reference AI in any way: no `Co-Authored-By`, no "Generated with ...",
    and no AI/assistant mentions in subject, body, or trailers. Same for PRs and tags.
  - Format: Conventional Commits, scope = app or area, e.g. `fix(dualcore_web_demo): ...`, `docs(fw-docs): ...`.
    Imperative subject <= 72 chars. Optional short bullets in body only if needed.
- Never commit secrets, `.venv/`, `build/`, `graphify-out/`, `.elf`/`.bin`/`.map`, or large generated sites.
- Docs: update the relevant `README.md`, `hardware/` guide, or regenerate `/fw-docs` when interfaces,
  pinouts, build steps, or application behavior change.
