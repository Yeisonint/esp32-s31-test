# Code knowledge graph (`graphify`)

The graph covers only `apps/` and lives in `apps/graphify-out/` (git-ignored, local per checkout). Add `--graph apps/graphify-out/graph.json`.

- Always use `git grep` / direct search FIRST for symbol definitions, usages, exact text, or known files.
- Use `graphify` (`query`, `path`, `explain`, `affected`) only when `apps/graphify-out/graph.json` exists AND it is cheaper than reading many files (architecture, cross-file paths, unfamiliar areas).
- Never read `apps/graphify-out/graph.json` or `apps/graphify-out/graph.html`.
- After changing files in `apps/`: `graphify update apps` (no API cost).
- Full rebuild: `graphify extract apps --code-only --force && graphify cluster-only apps --no-label --no-viz`.
