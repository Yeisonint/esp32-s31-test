#!/usr/bin/env bash
# fw_docs.sh - generate offline HTML documentation (Sphinx + sphinx_rtd_theme + Doxygen API, optional standalone HTML & C embed header).
#
# Usage:
#   fw_docs.sh [--app <name>] [--out <dir>] [--clean] [--standalone]
#              [--embed-header <path>] [--no-build] [--fresh-build]
#              [--version <label>] [--open] [--serve [port]]
#   fw_docs.sh --fetch-deps   (only command that uses the network)
#
# Options:
#   --app <name>           Limit inspection to one app under apps/ (repeatable; default: all apps).
#   --out <dir>            Output root (default: build/docs). Sources in <out>/src, site in <out>/html.
#   --clean                Remove <out>/src, <out>/html, and <out>/.doctrees before generating.
#   --standalone           Also write <out>/html/esp32_s31_docs_<version>_standalone.html.
#   --embed-header <path>  Write gzipped compact HTML as a C header for on-device web serving.
#   --no-build             Skip automatic firmware builds; reads existing build/<app> if present.
#   --fresh-build          Run ./scripts/build.sh -c hp on selected apps before extracting artifacts.
#   --version <label>      Version label for headers and standalone file name.
#   --fetch-deps           Download wheels once into ~/.cache/fw-docs/wheels/.
#   --open                 Print the file:// URL of index.html after building.
#   --serve [port]         Serve <out>/html on 127.0.0.1:<port> (default 8000) after building.
#
# Success: OK   docs <version>  <path>  (<n> files, <m> documented functions, <t>s)
# Failure: FAIL <step>: <error> + cause: + log: ~/.cache/build-logs/fw-docs.log

set -uo pipefail

SKILL_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
REPO="$(cd "$SKILL_DIR/../../.." && pwd)"
CACHE="${FW_DOCS_CACHE:-$HOME/.cache/fw-docs}"
WHEELS="$CACHE/wheels"
VENV="${FW_DOCS_VENV:-$CACHE/venv}"
LOG="$HOME/.cache/build-logs/fw-docs.log"
mkdir -p "${LOG%/*}"
: > "$LOG"

FETCH=0
APPS=()
OUT="$REPO/build/docs"
CLEAN=0
STANDALONE=0
EMBED_HEADER=""
NOBUILD=0
FRESH=0
VERSION_ARG=""
OPEN=0
SERVE=0
PORT=8000

while [[ $# -gt 0 ]]; do
    case "$1" in
        --fetch-deps) FETCH=1; shift ;;
        --app) APPS+=("$2"); shift 2 ;;
        --out) OUT="$2"; shift 2 ;;
        --clean) CLEAN=1; shift ;;
        --standalone) STANDALONE=1; shift ;;
        --embed-header) EMBED_HEADER="$2"; shift 2 ;;
        --no-build) NOBUILD=1; shift ;;
        --fresh-build) FRESH=1; shift ;;
        --version) VERSION_ARG="$2"; shift 2 ;;
        --open) OPEN=1; shift ;;
        --serve)
            SERVE=1; shift
            if [[ ${1:-} =~ ^[0-9]+$ ]]; then PORT="$1"; shift; fi
            ;;
        -h|--help)
            sed -n '2,/^set -uo/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'
            exit 0
            ;;
        *)
            echo "ERROR: unknown argument $1" >&2
            exit 64
            ;;
    esac
done

fail() {
    echo "FAIL $1: $2"
    echo "cause: $3"
    echo "log: $LOG"
    exit 1
}

REQ="$SKILL_DIR/requirements.txt"
if [[ $FETCH -eq 1 ]]; then
    mkdir -p "$WHEELS"
    echo "[fw-docs] downloading wheels into $WHEELS" >> "$LOG"
    if ! python3 -m pip download --only-binary=:all: -r "$REQ" -d "$WHEELS" >> "$LOG" 2>&1; then
        fail "fetch-deps" "pip download failed" "check network access or package pins in requirements.txt"
    fi
    rm -rf "$VENV"
    python3 -m venv "$VENV" >> "$LOG" 2>&1 || fail "fetch-deps" "venv creation failed" "check python3-venv"
    "$VENV/bin/pip" install --no-index --find-links "$WHEELS" -r "$REQ" >> "$LOG" 2>&1 \
        || fail "fetch-deps" "offline wheel install failed" "verify downloaded wheels in $WHEELS"
    echo "OK   fetch-deps  cached wheels at $WHEELS"
    exit 0
fi

if [[ ! -d "$WHEELS" ]]; then
    fail "deps" "offline wheel cache missing at $WHEELS" "run $0 --fetch-deps once while online"
fi

if [[ ! -x "$VENV/bin/sphinx-build" ]]; then
    rm -rf "$VENV"
    python3 -m venv "$VENV" >> "$LOG" 2>&1 || fail "venv" "cannot create $VENV" "check python3-venv"
    "$VENV/bin/pip" install --no-index --find-links "$WHEELS" -r "$REQ" >> "$LOG" 2>&1 \
        || fail "venv" "cannot install Sphinx from $WHEELS" "re-run $0 --fetch-deps"
fi

mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)"
T0=$(date +%s)

if [[ $CLEAN -eq 1 ]]; then
    rm -rf "$OUT/src" "$OUT/html" "$OUT/.doctrees" "$OUT/doxygen"
fi

if [[ $FRESH -eq 1 && $NOBUILD -eq 0 ]]; then
    targets=("${APPS[@]}")
    if [[ ${#targets[@]} -eq 0 ]]; then
        for d in "$REPO/apps"/*/; do
            [[ -f "${d}CMakeLists.txt" ]] && targets+=("$(basename "$d")")
        done
    fi
    for a in "${targets[@]}"; do
        echo "[fw-docs] building $a (hpcore)" >> "$LOG"
        if ! "$REPO/scripts/build.sh" -c hp "$a" >> "$LOG" 2>&1; then
            fail "build" "failed building app $a" "inspect $LOG"
        fi
    done
fi

GEN_ARGS=(--out "$OUT")
for a in "${APPS[@]}"; do
    GEN_ARGS+=(--app "$a")
done
[[ -n "$VERSION_ARG" ]] && GEN_ARGS+=(--version "$VERSION_ARG")
[[ $STANDALONE -eq 1 ]] && GEN_ARGS+=(--standalone)
[[ -n "$EMBED_HEADER" ]] && GEN_ARGS+=(--embed-header "$EMBED_HEADER")

if ! "$VENV/bin/python" "$SKILL_DIR/scripts/gen_docs.py" "${GEN_ARGS[@]}" >> "$LOG" 2>&1; then
    fail "gen_docs" "source generation failed" "check $LOG"
fi

if ! "$VENV/bin/sphinx-build" -b html -d "$OUT/.doctrees" "$OUT/src" "$OUT/html" >> "$LOG" 2>&1; then
    fail "sphinx" "sphinx-build failed" "check $LOG"
fi

CHECK_TARGETS=("$OUT/html")
if ! "$VENV/bin/python" "$SKILL_DIR/scripts/offline_check.py" "${CHECK_TARGETS[@]}" >> "$LOG" 2>&1; then
    fail "offline" "external network resource reference detected" "check $LOG"
fi

T1=$(date +%s)
DT=$((T1 - T0))

STATS="$OUT/src/stats.json"
VER="dev"; FNS=0; SA_PATH=""; SA_BYTES=0; EMB_PATH=""; EMB_BYTES=0
if [[ -f "$STATS" ]]; then
    read -r VER FNS SA_PATH SA_BYTES EMB_PATH EMB_BYTES < <("$VENV/bin/python" - "$STATS" <<'PY'
import json, sys
d = json.load(open(sys.argv[1]))
print(
    d.get("version", "dev"),
    d.get("functions", 0),
    d.get("standalone_path", "-") or "-",
    d.get("standalone_bytes", 0),
    d.get("embed_header", "-") or "-",
    d.get("embed_bytes", 0),
)
PY
)
fi

HTML_COUNT=$(find "$OUT/html" -type f -name '*.html' | wc -l)
REL_INDEX="${OUT#"$REPO"/}/html/index.html"
echo "OK   docs ${VER}  ${REL_INDEX}  (${HTML_COUNT} html files, ${FNS} documented functions, ${DT}s)"
if [[ $STANDALONE -eq 1 && -n "$SA_PATH" && "$SA_PATH" != "-" && -f "$SA_PATH" ]]; then
    REL_SA="${SA_PATH#"$REPO"/}"
    echo "OK   docs standalone  ${REL_SA}  (${SA_BYTES} bytes)"
fi
if [[ -n "$EMB_PATH" && "$EMB_PATH" != "-" && -f "$EMB_PATH" ]]; then
    REL_EMB="${EMB_PATH#"$REPO"/}"
    echo "OK   docs embed  ${REL_EMB}  (${EMB_BYTES} bytes gz)"
fi
[[ $OPEN -eq 1 ]] && echo "file://${OUT}/html/index.html"

if [[ $SERVE -eq 1 ]]; then
    exec "$VENV/bin/python" "$SKILL_DIR/scripts/serve_docs.py" --dir "$OUT/html" --port "$PORT"
fi
