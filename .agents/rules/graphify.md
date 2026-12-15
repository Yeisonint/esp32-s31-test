# Code knowledge graphs (`graphify`)

The repository application graph lives under `apps/graphify-out/` (one graph for user application code; no graph at repo root so vendored `zephyr/`, `modules/`, and `bootloader/` are excluded).

| Graph | Covers | Excluded |
|---|---|---|
| `apps/graphify-out/` | Application sources and configs under `apps/` | `zephyr/`, `modules/`, `bootloader/`, `build/`, `.venv/` |

## Query before searching
- When `apps/graphify-out/graph.json` exists, query the graph before broad grepping for cross-file app questions:
  `graphify query "<question>" --graph apps/graphify-out/graph.json`
- Relationships: `graphify path "<A>" "<B>" --graph apps/graphify-out/graph.json`.
  Focused concept: `graphify explain "<X>" --graph apps/graphify-out/graph.json`.
  Impact of a change: `graphify affected "<X>" --graph apps/graphify-out/graph.json`.
- Read raw files only for the line ranges the graph or targeted grep already located.
- For Zephyr kernel/driver internals, search directly inside `zephyr/` or `modules/` without modifying them.
- Include this rule in subagent prompts that explore `apps/`.

## Keep the graph current
- After modifying files in `apps/`, update the graph (AST only, zero API cost):
  `graphify update apps`
- Full rebuild (e.g. after adding/deleting apps or fresh clone):
  `graphify extract apps --code-only --force && graphify cluster-only apps --no-label --no-viz`
- `graphify-out/` is git-ignored and local to each checkout. Never commit it.
