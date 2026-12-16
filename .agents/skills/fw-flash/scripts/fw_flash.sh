#!/usr/bin/env bash
# fw_flash.sh - concise wrapper over scripts/flash.sh logging verbose output to ~/.cache/build-logs/fw-flash.log.
#
# Usage: fw_flash.sh [--app <name>] [--core hp|lp] [--port <dev>] [--reset] [--monitor|--monitor-only] [--build-dir <dir>]

set -uo pipefail

SKILL_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
REPO="$(cd "$SKILL_DIR/../../.." && pwd)"
LOG="$HOME/.cache/build-logs/fw-flash.log"
mkdir -p "${LOG%/*}"
: > "$LOG"

APP="dualcore_web_demo"
CORE="hp"
PORT=""
RESET=0
MONITOR=0
MON_ONLY=0
BUILD_DIR=""

while [[ $# -gt 0 ]]; do
    case "$1" in
        -a|--app) APP="$2"; shift 2 ;;
        -c|--core) CORE="$2"; shift 2 ;;
        -p|--port) PORT="$2"; shift 2 ;;
        -r|--reset) RESET=1; shift ;;
        -m|--monitor) MONITOR=1; shift ;;
        --monitor-only) MON_ONLY=1; shift ;;
        -d|--build-dir) BUILD_DIR="$2"; shift 2 ;;
        -h|--help)
            sed -n '2,/^set -uo/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'
            exit 0
            ;;
        *)
            if [[ "$1" != -* ]]; then APP="$1"; shift
            else echo "ERROR: unknown argument $1" >&2; exit 64; fi
            ;;
    esac
done

fail() {
    echo "FAIL $1: $2"
    echo "cause: $3"
    echo "log: $LOG"
    exit 1
}

CMD=("$REPO/scripts/flash.sh" -c "$CORE")
[[ -n "$PORT" ]] && CMD+=(-p "$PORT")
[[ $RESET -eq 1 ]] && CMD+=(-r)
[[ -n "$BUILD_DIR" ]] && CMD+=(-d "$BUILD_DIR")
[[ $MON_ONLY -eq 1 ]] && CMD+=(--monitor-only)
[[ $MONITOR -eq 1 && $MON_ONLY -eq 0 ]] && CMD+=(-m)
CMD+=("$APP")

if [[ $MONITOR -eq 1 || $MON_ONLY -eq 1 ]]; then
    exec "${CMD[@]}"
fi

T0=$(date +%s)
if ! "${CMD[@]}" >> "$LOG" 2>&1; then
    ERR=$(grep -E "Error:|ERROR:|Failed|FATAL|No serial" "$LOG" | head -n 1 || true)
    fail "$APP flash" "${ERR:-flash failed}" "check port attachment ($PORT) and inspect $LOG"
fi
T1=$(date +%s)
echo "OK   flash ${APP} (${CORE})  port=${PORT:-auto}  ($((T1 - T0))s)"
