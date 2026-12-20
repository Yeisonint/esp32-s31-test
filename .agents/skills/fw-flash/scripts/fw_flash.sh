#!/usr/bin/env bash
# fw_flash.sh - skill entry point for scripts/flash.sh (one OK/FAIL line).
#
# Usage: fw_flash.sh [--app <name>] [--core hp|lp] [--port <dev>] [--reset]
#        [--monitor|--monitor-only] [--build-dir <dir>] [--verbose]
set -euo pipefail

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../.." && pwd)"
ARGS=()
while [[ $# -gt 0 ]]; do
    case "$1" in
        -a|--app) ARGS+=("${2:?--app needs a value}"); shift 2 ;;
        --reset) ARGS+=(--watchdog-reset); shift ;;
        *) ARGS+=("$1"); shift ;;
    esac
done
exec "${REPO}/scripts/flash.sh" "${ARGS[@]}"
