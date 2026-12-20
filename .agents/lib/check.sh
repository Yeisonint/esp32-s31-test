#!/usr/bin/env bash
# check.sh - run a saved verification script and print only a summary, one line per step.
#
# Usage: check.sh <name> [args...]   run .agents/checks/<name>.sh from the repo root
#        check.sh --list             list the saved checks
#
# A check file only lists steps (args are available as $1, $2...):
#   step build  ./scripts/build.sh app
#   step tests  npm test
#   show status curl -fsS -m 5 http://device/api/status     # also prints the last output line (a value to read)
# Full output: ${RUN_LOG_DIR:-$HOME/.cache/run-logs}/check-<name>.log. Exit 1 if any step fails.
set -u
[ $# -ge 1 ] || { sed -n '2,12p' "$0"; exit 64; }
cd "$(git rev-parse --show-toplevel 2>/dev/null || pwd)" || exit 1
if [ "$1" = --list ]; then
  for f in .agents/checks/*.sh; do [ -f "$f" ] && basename "$f" .sh; done; exit 0
fi
name="$1"; shift
file=".agents/checks/$name.sh"
[ -f "$file" ] || { echo "check not found: $file" >&2; exit 66; }
bash -n "$file" || exit 65
logdir="${RUN_LOG_DIR:-$HOME/.cache/run-logs}"; mkdir -p "$logdir"
log="$logdir/check-$name.log"; : > "$log"
passed=0; failed=0

step() {
  local label="$1" out rc errs; shift
  out="$("$@" 2>&1)"; rc=$?
  printf '=== %s: %s\n%s\n' "$label" "$*" "$out" >> "$log"
  if [ $rc -eq 0 ]; then passed=$((passed+1)); echo "OK   $label"; return 0; fi
  failed=$((failed+1)); echo "FAIL $label (exit $rc)"
  errs="$(printf '%s\n' "$out" | grep -iE 'error|fail|fatal|undefined|not found|panic|exception' | head -n 3)"
  [ -n "$errs" ] || errs="$(printf '%s\n' "$out" | tail -n 3)"
  printf '%s\n' "$errs" | cut -c1-200 | sed 's/^/     /'
  return $rc
}
show() {
  local label="$1"
  step "$@" || return $?
  tail -n 1 "$log" | cut -c1-300 | sed "s/^/     $label: /"
}

. "./$file"
[ $((passed+failed)) -gt 0 ] || { echo "FAIL [$name] no steps ran"; exit 1; }
[ $failed -eq 0 ] && r=OK || r=FAIL
echo "$r [$name] $passed passed, $failed failed  log: $log"
[ $failed -eq 0 ]
