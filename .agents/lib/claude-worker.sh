#!/usr/bin/env bash
# claude-worker.sh - run one task in a clean Claude Code session (own CLI, own account), prompt on stdin.
#
# Usage: claude-worker.sh <profile> [--model M] < prompt.md      (run from the repo root)
#
# Clean = --safe-mode: no CLAUDE.md/AGENTS.md, rules, memory, skills, plugins, hooks, agents or MCP servers.
# The login and the permission rules in settings.json stay active (deny rules such as Read(./.env) still apply).
# Everything the worker knows comes from the prompt and one profile file, first match of:
#   .agents/workers/<profile>.md        this repository (add one per kind of task: frontend, firmware, migrations...)
#   <toolkit>/orchestration/workers/    defaults: coder, reviewer, reader
# Profile = frontmatter (tools, allow, max_turns, optional model/effort) + the rules, in the body.
# Env: AGENT_CLAUDE_EFFORT, AGENT_MAX_TURNS, AGENT_CLAUDE_ARGS (appended).
set -uo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
[ $# -ge 1 ] || { sed -n '2,14p' "$0"; exit 64; }
profile="$1"; shift; model=""
[ "${1:-}" = --model ] && model="${2:-}"
file=""
for d in .agents/workers "$here/../workers"; do
  [ -f "$d/$profile.md" ] && { file="$d/$profile.md"; break; }
done
[ -n "$file" ] || { echo "worker profile not found: $profile (.agents/workers/$profile.md)" >&2; exit 66; }

key() { awk -v k="$1:" '{sub(/\r$/,"")} NR==1&&/^---/{f=1;next} f&&/^---/{exit} f&&index($0,k)==1{sub(/^[^:]*:[ ]*/,""); print; exit}' "$file"; }
body="$(awk '{sub(/\r$/,"")} NR==1&&/^---/{f=1;next} f==1&&/^---/{f=2;next} f!=1' "$file")"
tools="$(key tools)"; allow="$(key allow)"; turns="${AGENT_MAX_TURNS:-$(key max_turns)}"
[ -n "$tools" ] && [ -n "$body" ] || { echo "worker profile needs tools: and a body with rules: $file" >&2; exit 65; }
[ -n "$model" ] || model="$(key model)"
[ -n "$model" ] || model=sonnet
effort="${AGENT_CLAUDE_EFFORT:-$(key effort)}"
[ -n "$effort" ] || case "$model" in *haiku*) effort=low;; *opus*) effort=high;; *) effort=medium;; esac

args=(-p --output-format text --safe-mode --strict-mcp-config --model "$model" --effort "$effort" --max-turns "${turns:-40}"
      --tools "$tools" --allowedTools "${allow:-$tools}" --append-system-prompt "$body")
case ",$tools," in
  *,Edit,*|*,Write,*) args+=(--permission-mode acceptEdits);;
  *) args+=(--disallowedTools "Edit,Write,NotebookEdit");;
esac
echo ">> claude worker: profile=$file model=$model effort=$effort max_turns=${turns:-40}" >&2
# shellcheck disable=SC2086
exec claude "${args[@]}" ${AGENT_CLAUDE_ARGS:-}
