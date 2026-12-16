#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
VENV_BIN="${ROOT_DIR}/.venv/bin"

BOARD_HP="esp32s31_function_coreboard/esp32s31/hpcore"
BOARD_LP="esp32s31_function_coreboard/esp32s31/lpcore"

usage() {
    cat <<EOF
Usage: $(basename "$0") [options] <app> [-- <extra_west_build_args>]

Build a Zephyr application for ESP32-S31 (hpcore, lpcore, or both).

Arguments:
  <app>                     Folder name under apps/ (e.g. dualcore_web_demo),
                            relative path to a Zephyr app, or absolute path.

Options:
  -c, --core <hp|lp|both>   Target core (also accepts: hpcore, lpcore, all).
                            Default: both
  -p, --pristine            Pristine build (-p always).
      --no-sysbuild         Disable --sysbuild on hpcore (use Simple Boot).
      --sysbuild            Force --sysbuild even on lpcore.
  -S, --snippet <name>      Apply a Zephyr snippet (repeatable).
  -d, --build-dir <dir>     Base output directory (default: build/<app>).
  -h, --help                Show this help message.

Examples:
  $(basename "$0") dualcore_web_demo
  $(basename "$0") -c hp dualcore_web_demo
  $(basename "$0") -c hp -p hello_dualcore
  $(basename "$0") -c hp --no-sysbuild /absolute/path/to/my_app
  $(basename "$0") -S espressif-flash-16M dualcore_web_demo -- -DCONFIG_LOG=y
EOF
}

list_available_apps() {
    if [[ -d "${ROOT_DIR}/apps" ]]; then
        local found=0
        for d in "${ROOT_DIR}/apps"/*/; do
            if [[ -f "${d}CMakeLists.txt" ]]; then
                if [[ $found -eq 0 ]]; then
                    echo "Available apps in apps/:" >&2
                    found=1
                fi
                echo "  - $(basename "$d")" >&2
            fi
        done
        if [[ $found -eq 0 ]]; then
            echo "No apps with CMakeLists.txt found in ${ROOT_DIR}/apps/." >&2
        fi
    fi
}

CORE_SELECT="both"
PRISTINE=0
SYSBUILD_MODE="auto"
BUILD_BASE=""
SNIPPETS=()
EXTRA_ARGS=()
APP_ARG=""

while [[ $# -gt 0 ]]; do
    case "$1" in
        -c|--core)
            [[ $# -ge 2 ]] || { echo "Error: $1 requires a value." >&2; exit 1; }
            CORE_SELECT="$2"
            shift 2
            ;;
        --core=*)
            CORE_SELECT="${1#*=}"
            shift
            ;;
        -p|--pristine)
            PRISTINE=1
            shift
            ;;
        --no-sysbuild)
            SYSBUILD_MODE="no"
            shift
            ;;
        --sysbuild)
            SYSBUILD_MODE="yes"
            shift
            ;;
        -S|--snippet)
            [[ $# -ge 2 ]] || { echo "Error: $1 requires a snippet name." >&2; exit 1; }
            SNIPPETS+=("$2")
            shift 2
            ;;
        --snippet=*)
            SNIPPETS+=("${1#*=}")
            shift
            ;;
        -d|--build-dir)
            [[ $# -ge 2 ]] || { echo "Error: $1 requires a directory." >&2; exit 1; }
            BUILD_BASE="$2"
            shift 2
            ;;
        --build-dir=*)
            BUILD_BASE="${1#*=}"
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        --)
            shift
            EXTRA_ARGS+=("$@")
            break
            ;;
        -*)
            echo "Error: unknown option '$1'." >&2
            usage >&2
            exit 1
            ;;
        *)
            if [[ -z "${APP_ARG}" ]]; then
                APP_ARG="$1"
            else
                echo "Error: unexpected positional argument '$1'. Use '--' before extra west/CMake flags." >&2
                exit 1
            fi
            shift
            ;;
    esac
done

if [[ -z "${APP_ARG}" ]]; then
    echo "Error: you must specify the application name or path." >&2
    echo "" >&2
    list_available_apps
    echo "" >&2
    usage >&2
    exit 1
fi

if [[ ! -x "${VENV_BIN}/west" ]]; then
    echo "Error: ${VENV_BIN}/west not found." >&2
    echo "Run first: ./scripts/setup.sh" >&2
    exit 1
fi

# Resolve application path (absolute, under apps/, or relative)
APP_DIR=""
if [[ "${APP_ARG}" == /* ]]; then
    CANDIDATE="$(realpath -m "${APP_ARG}")"
    if [[ -f "${CANDIDATE}/CMakeLists.txt" ]]; then
        APP_DIR="${CANDIDATE}"
    fi
elif [[ -f "${ROOT_DIR}/apps/${APP_ARG}/CMakeLists.txt" ]]; then
    APP_DIR="$(realpath "${ROOT_DIR}/apps/${APP_ARG}")"
elif [[ -f "${APP_ARG}/CMakeLists.txt" ]]; then
    APP_DIR="$(realpath "${APP_ARG}")"
elif [[ -f "${ROOT_DIR}/${APP_ARG}/CMakeLists.txt" ]]; then
    APP_DIR="$(realpath "${ROOT_DIR}/${APP_ARG}")"
fi

if [[ -z "${APP_DIR}" ]]; then
    echo "Error: no valid Zephyr app (with CMakeLists.txt) found for '${APP_ARG}'." >&2
    list_available_apps
    exit 1
fi

APP_NAME="$(basename "${APP_DIR}")"

if [[ -z "${BUILD_BASE}" ]]; then
    BUILD_BASE="${ROOT_DIR}/build/${APP_NAME}"
else
    BUILD_BASE="$(realpath -m "${BUILD_BASE}")"
fi

CORES=()
case "${CORE_SELECT}" in
    hp|hpcore)
        CORES=("hpcore")
        ;;
    lp|lpcore)
        CORES=("lpcore")
        ;;
    both|all)
        CORES=("hpcore" "lpcore")
        ;;
    *)
        echo "Error: invalid core '${CORE_SELECT}'. Use: hp, lp, or both." >&2
        exit 1
        ;;
esac

export PATH="${VENV_BIN}:${PATH}"
unset ZEPHYR_BASE

cd "${ROOT_DIR}"

APPLIED_ZEPHYR_PATCHES=()

cleanup_zephyr_patches() {
    local count=${#APPLIED_ZEPHYR_PATCHES[@]}
    [[ ${count} -gt 0 ]] || return 0
    for (( idx=count-1; idx>=0; idx-- )); do
        local p="${APPLIED_ZEPHYR_PATCHES[$idx]}"
        if git -C "${ROOT_DIR}/zephyr" apply --reverse --check "${p}" >/dev/null 2>&1; then
            if git -C "${ROOT_DIR}/zephyr" apply --reverse "${p}" >/dev/null 2>&1; then
                echo "Reverted Zephyr patch: $(basename "${p}")"
            fi
        fi
    done
    APPLIED_ZEPHYR_PATCHES=()
}

apply_zephyr_patches() {
    local patch_dir="${ROOT_DIR}/patches/zephyr"
    [[ -d "${patch_dir}" ]] || return 0
    for p in "${patch_dir}"/*.patch; do
        [[ -e "${p}" ]] || continue
        if git -C "${ROOT_DIR}/zephyr" apply --reverse --check "${p}" >/dev/null 2>&1; then
            echo "Zephyr patch already applied: $(basename "${p}")"
        else
            git -C "${ROOT_DIR}/zephyr" apply "${p}"
            APPLIED_ZEPHYR_PATCHES+=("${p}")
            echo "Applied Zephyr patch for build: $(basename "${p}")"
        fi
    done
}

build_core() {
    local core="$1"
    local board=""
    local use_sysbuild=0

    if [[ "${core}" == "hpcore" ]]; then
        board="${BOARD_HP}"
        if [[ "${SYSBUILD_MODE}" != "no" ]]; then
            use_sysbuild=1
        fi
    else
        board="${BOARD_LP}"
        if [[ "${SYSBUILD_MODE}" == "yes" ]]; then
            use_sysbuild=1
        fi
    fi

    local out_dir="${BUILD_BASE}/${core}"
    local cmd=(west build -b "${board}" "${APP_DIR}" -d "${out_dir}")

    if [[ ${PRISTINE} -eq 1 ]]; then
        cmd+=(-p always)
    fi
    if [[ ${use_sysbuild} -eq 1 ]]; then
        cmd+=(--sysbuild)
    fi
    for snip in "${SNIPPETS[@]}"; do
        cmd+=(-S "${snip}")
    done
    if [[ ${#EXTRA_ARGS[@]} -gt 0 ]]; then
        cmd+=("${EXTRA_ARGS[@]}")
    fi

    echo "============================================================"
    echo "Building '${APP_NAME}' for ${core} (${board})"
    echo "  App:      ${APP_DIR}"
    echo "  Output:   ${out_dir}"
    echo "  Sysbuild: $([[ ${use_sysbuild} -eq 1 ]] && echo 'yes' || echo 'no')"
    echo "============================================================"

    "${cmd[@]}"

    echo ""
    echo "Generated artifacts for ${core}:"
    find "${out_dir}" -maxdepth 3 \( -name "zephyr.bin" -o -name "zephyr.elf" \) | sort | sed 's/^/  - /'
    echo ""
}

trap cleanup_zephyr_patches EXIT INT TERM
apply_zephyr_patches

for core in "${CORES[@]}"; do
    build_core "${core}"
done

echo "Build completed successfully."
