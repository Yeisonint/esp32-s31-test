# Code knowledge graph (`graphify`)

The graph covers only `apps/` and lives in `apps/graphify-out/` (git-ignored, local per checkout). Add `--graph apps/graphify-out/graph.json`.

- Cross-file questions: `graphify query "<question>"`, `graphify path "<A>" "<B>"`, `graphify explain "<X>"`, `graphify affected "<X>"`.
  To find where a symbol is defined or used, use `git grep`.
- After changing files in `apps/`: `graphify update apps` (no API cost).
- Full rebuild: `graphify extract apps --code-only --force && graphify cluster-only apps --no-label --no-viz`.
