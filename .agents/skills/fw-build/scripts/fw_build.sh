#!/usr/bin/env bash
# fw_build.sh - skill entry point for scripts/build.sh (one OK/FAIL line per core).
#
# Usage: fw_build.sh --app <name|path> [--core hp|lp|both] [--pristine] [--mem] [--verbose]
#        [--build-dir <dir>] [--snippet <name>] [--no-sysbuild|--sysbuild] [-- <west args>]
set -euo pipefail

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../.." && pwd)"
ARGS=()
while [[ $# -gt 0 ]]; do
    case "$1" in
        -a|--app) ARGS+=("${2:?--app needs a value}"); shift 2 ;;
        *) ARGS+=("$1"); shift ;;
    esac
done
exec "${REPO}/scripts/build.sh" "${ARGS[@]}"
