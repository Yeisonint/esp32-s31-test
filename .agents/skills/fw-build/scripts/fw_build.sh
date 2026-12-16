#!/usr/bin/env bash
# fw_build.sh - concise wrapper over scripts/build.sh logging verbose output to ~/.cache/build-logs/fw-build.log.
#
# Usage: fw_build.sh --app <name|path> [--core hp|lp|both] [--pristine] [--build-dir <dir>] [--snippet <name>] [--no-sysbuild|--sysbuild]

set -uo pipefail

SKILL_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
REPO="$(cd "$SKILL_DIR/../../.." && pwd)"
LOG="$HOME/.cache/build-logs/fw-build.log"
mkdir -p "${LOG%/*}"
: > "$LOG"

APP=""
CORE="both"
PRISTINE=0
BUILD_DIR=""
SYSBUILD_FLAG=""
SNIPPETS=()
EXTRA_ARGS=()

while [[ $# -gt 0 ]]; do
    case "$1" in
        -a|--app) APP="$2"; shift 2 ;;
        -c|--core) CORE="$2"; shift 2 ;;
        -p|--pristine) PRISTINE=1; shift ;;
        -d|--build-dir) BUILD_DIR="$2"; shift 2 ;;
        -S|--snippet) SNIPPETS+=("$2"); shift 2 ;;
        --no-sysbuild) SYSBUILD_FLAG="--no-sysbuild"; shift ;;
        --sysbuild) SYSBUILD_FLAG="--sysbuild"; shift ;;
        -h|--help)
            sed -n '2,/^set -uo/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'
            exit 0
            ;;
        --) shift; EXTRA_ARGS+=("$@"); break ;;
        *)
            if [[ -z "$APP" && "$1" != -* ]]; then
                APP="$1"; shift
            else
                echo "ERROR: unknown argument $1" >&2; exit 64
            fi
            ;;
    esac
done

fail() {
    echo "FAIL $1: $2"
    echo "cause: $3"
    echo "log: $LOG"
    exit 1
}

[[ -n "$APP" ]] || fail "build" "missing --app <name>" "pass --app dualcore_web_demo or similar"

CMD=("$REPO/scripts/build.sh" -c "$CORE")
[[ $PRISTINE -eq 1 ]] && CMD+=(-p)
[[ -n "$BUILD_DIR" ]] && CMD+=(-d "$BUILD_DIR")
[[ -n "$SYSBUILD_FLAG" ]] && CMD+=("$SYSBUILD_FLAG")
for s in "${SNIPPETS[@]}"; do CMD+=(-S "$s"); done
CMD+=("$APP")
[[ ${#EXTRA_ARGS[@]} -gt 0 ]] && CMD+=(-- "${EXTRA_ARGS[@]}")

T0=$(date +%s)
if ! "${CMD[@]}" >> "$LOG" 2>&1; then
    ERR=$(grep -E "error:|FATAL ERROR:|overflowed by|FAILED:" "$LOG" | head -n 1 || true)
    fail "$APP build" "${ERR:-build failed}" "inspect compiler or linker errors in $LOG"
fi
T1=$(date +%s)
DT=$((T1 - T0))

SRAM=$(grep -E "sram0_0_seg:" "$LOG" | tail -n 1 | awk '{print $2, $3, $6}' || true)
FLASH=$(grep -E "FLASH:" "$LOG" | tail -n 1 | awk '{print $2, $3, $6}' || true)
echo "OK   build ${APP} (${CORE})  sram=${SRAM:-n/a}  flash=${FLASH:-n/a}  (${DT}s)"
