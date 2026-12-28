# Agent roles, models and quota

Every model call resends the whole conversation: cost = context size x number of calls. Keep both small.

| Task | Who |
|---|---|
| Trivial or already understood (question, config tweak, fix in 1-2 files) | main session, directly |
| Noisy reading (many files, long logs) or mechanical edits | `Explore` subagent, returns only the conclusion |
| Substantial code (several files, or a solution not known yet) | `implementer`, or the other provider, with a brief |
| Review of non-trivial code | Antigravity / Helium (`implementer`) -> Claude latest `sonnet` (`medium` effort); Claude -> Gemini Neon (`medium`) |

| Tier | Claude | Antigravity (always medium) | Use |
|---|---|---|---|
| small | `haiku` | Helium | search, mechanical edits |
| medium | `sonnet` | Neon | code, reviews |
| large | `opus` | Carbon | planning, hard bugs |

- Definitions in `.agents/` declare a `tier`, never a model. Use the lowest tier that fits; go up only after a real failure.
- Briefs: max ~25 lines, general and direct: goal, files in scope, constraints, check name. No code except a diff to review.
- Claude runs only through its own CLI and Anthropic account, never as a model inside Antigravity:
  `.agents/lib/claude-worker.sh <profile> [--model haiku|sonnet|opus] < brief.md`. It is a clean session that sees only the brief and
  `.agents/workers/<profile>.md` (`coder`, `reviewer` pinning `model: sonnet`, `effort: medium`).
- Gemini from Claude: `agy -p "Read <brief.md> and review it" --mode plan --model gemini-4-neon-medium`.
- No swarms or parallel workers unless the user asks in that request. One task per conversation; split large requests into phases and
  stop after each one.
- Stop and report after the same failure twice, or ~40 tool steps without reaching the goal.
