# Agent roles and model tiers

Agent and skill definitions in `.agents/` are provider-neutral: they declare a `tier`, never a model.
Each agent tool maps the tier to a similar model of its own provider. Only the Claude Code stubs in
`.claude/` carry a concrete `model:` (derived from the tier).

## Tiers

| Tier | Role | Claude Code (Anthropic) | Codex (OpenAI) | Antigravity / Gemini CLI (Google) |
|---|---|---|---|---|
| large | lead (main session) | Opus | current flagship GPT model, high reasoning | current Gemini Pro, high thinking |
| medium | `implementer` | Sonnet (`model: sonnet`) | current GPT-Codex model | current Gemini Pro, default thinking |
| small | `Explore` | Haiku (`model: haiku`) | current `mini` model | current Gemini Flash |

Other providers: pick the closest equivalent (`large` = top reasoning, `medium` = everyday coding,
`small` = fast/cheap).

## Who does what

- **Lead (`large`)**: explores architecture/design questions (after `Explore`), writes the spec before
  changing code, reviews every diff and output, handles complex bugs or cross-module refactoring when
  `implementer` stalls, and runs the final verification.
- **`implementer` (`medium`)**: implements code changes from the lead's spec, writes/updates docs and
  builds to verify. Stops and reports if a spec is ambiguous or the same failure repeats twice.
- **`Explore` (`small`)**: fast file/symbol lookup, collecting build/command output, and mechanical edits.
