#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
VENV_BIN="${ROOT_DIR}/.venv/bin"

usage() {
    cat <<EOF
Usage: $(basename "$0") [options] [app] [-- <extra_west_flash_args>]

Flash an existing ESP32-S31 build and optionally open the serial monitor.

Arguments:
  [app]                     App name under apps/ or path (default: dualcore_web_demo).

Options:
  -c, --core <hp|lp>        Core to flash/monitor (hp/hpcore or lp/lpcore).
                            Default: hp
  -d, --build-dir <dir>     Exact build directory (overrides build/<app>/<core>).
  -p, --port <device>       Serial port device (e.g. /dev/ttyACM0 or /dev/ttyUSB0).
  -r, --watchdog-reset      Use --reset-type watchdog-reset (useful for USB Serial/JTAG).
  -m, --monitor             Open 'west espressif monitor' after flashing.
      --monitor-only        Only open the serial monitor without flashing.
  -v, --verbose             Stream the full esptool/west output.
  -h, --help                Show this help message.

Examples:
  $(basename "$0") dualcore_web_demo -m
  $(basename "$0") -c hp -p /dev/ttyACM0 -r dualcore_web_demo -m
  $(basename "$0") --monitor-only dualcore_web_demo
EOF
}

CORE_SELECT="hpcore"
BUILD_DIR=""
PORT=""
WATCHDOG_RESET=0
RUN_MONITOR=0
VERBOSE=0
LOG="${BUILD_LOG_DIR:-${HOME}/.cache/build-logs}/fw-flash.log"
MONITOR_ONLY=0
APP_ARG="dualcore_web_demo"
APP_SET=0
EXTRA_ARGS=()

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
        -d|--build-dir)
            [[ $# -ge 2 ]] || { echo "Error: $1 requires a directory." >&2; exit 1; }
            BUILD_DIR="$2"
            shift 2
            ;;
        --build-dir=*)
            BUILD_DIR="${1#*=}"
            shift
            ;;
        -p|--port)
            [[ $# -ge 2 ]] || { echo "Error: $1 requires a serial port." >&2; exit 1; }
            PORT="$2"
            shift 2
            ;;
        --port=*)
            PORT="${1#*=}"
            shift
            ;;
        -r|--watchdog-reset)
            WATCHDOG_RESET=1
            shift
            ;;
        -m|--monitor)
            RUN_MONITOR=1
            shift
            ;;
        -v|--verbose)
            VERBOSE=1
            shift
            ;;
        --monitor-only)
            MONITOR_ONLY=1
            RUN_MONITOR=1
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
            if [[ ${APP_SET} -eq 0 ]]; then
                APP_ARG="$1"
                APP_SET=1
            else
                echo "Error: unexpected positional argument '$1'." >&2
                exit 1
            fi
            shift
            ;;
    esac
done

if [[ ! -x "${VENV_BIN}/west" ]]; then
    echo "Error: ${VENV_BIN}/west not found." >&2
    echo "Run first: ./scripts/setup.sh" >&2
    exit 1
fi

case "${CORE_SELECT}" in
    hp|hpcore)
        CORE_NAME="hpcore"
        ;;
    lp|lpcore)
        CORE_NAME="lpcore"
        ;;
    *)
        echo "Error: invalid core '${CORE_SELECT}'. Use: hp or lp." >&2
        exit 1
        ;;
esac

if [[ -z "${BUILD_DIR}" ]]; then
    APP_NAME="$(basename "${APP_ARG%/}")"
    BUILD_DIR="${ROOT_DIR}/build/${APP_NAME}/${CORE_NAME}"
else
    BUILD_DIR="$(realpath -m "${BUILD_DIR}")"
fi

if [[ ! -d "${BUILD_DIR}" ]]; then
    echo "Error: build directory '${BUILD_DIR}' does not exist." >&2
    echo "Build first with: ./scripts/build.sh -c ${CORE_NAME} ${APP_ARG}" >&2
    exit 1
fi

export PATH="${VENV_BIN}:${PATH}"
unset ZEPHYR_BASE

if [[ ${MONITOR_ONLY} -eq 0 ]]; then
    # Flash exactly what build.sh produced: a rebuild here would run without the
    # temporary patches/zephyr/*.patch and fail or silently drop them.
    FLASH_BASE_CMD=(west flash -d "${BUILD_DIR}" --no-rebuild)
    if [[ -n "${PORT}" ]]; then
        FLASH_BASE_CMD+=(--esp-device "${PORT}")
    fi

    mkdir -p "${LOG%/*}"
    : >"${LOG}"

    # Run one flash command quietly; on failure print the cause and stop.
    run_flash() {
        local rc=0
        if [[ ${VERBOSE} -eq 1 ]]; then
            "$@" 2>&1 | tee -a "${LOG}" || rc=$?
        else
            "$@" >>"${LOG}" 2>&1 || rc=$?
        fi
        if [[ ${rc} -ne 0 ]]; then
            echo "FAIL flash ${BUILD_DIR#"${ROOT_DIR}"/} port=${PORT:-auto} (exit ${rc})"
            grep -E 'Error|ERROR|FATAL|Failed|No serial' "${LOG}" | head -n 3 | cut -c1-200 | sed 's/^/     /' || true
            echo "     log: ${LOG}"
            exit "${rc}"
        fi
    }

    DOMAINS=()
    if [[ ${WATCHDOG_RESET} -eq 1 && -f "${BUILD_DIR}/domains.yaml" ]]; then
        mapfile -t DOMAINS < <("${VENV_BIN}/python" - "${BUILD_DIR}/domains.yaml" <<'EOF'
import sys, yaml
with open(sys.argv[1], "r", encoding="utf-8") as f:
    data = yaml.safe_load(f) or {}
order = data.get("flash_order") or [d["name"] for d in data.get("domains", []) if "name" in d]
for name in order:
    print(name)
EOF
)
    fi

    if [[ ${WATCHDOG_RESET} -eq 1 && ${#DOMAINS[@]} -gt 1 ]]; then
        for idx in "${!DOMAINS[@]}"; do
            domain="${DOMAINS[$idx]}"
            FLASH_CMD=("${FLASH_BASE_CMD[@]}" --domain "${domain}")
            if [[ $((idx + 1)) -lt ${#DOMAINS[@]} ]]; then
                FLASH_CMD+=(--no-reset)
            else
                FLASH_CMD+=(--reset-type watchdog-reset)
            fi
            if [[ ${#EXTRA_ARGS[@]} -gt 0 ]]; then
                FLASH_CMD+=("${EXTRA_ARGS[@]}")
            fi
            run_flash "${FLASH_CMD[@]}"
        done
    else
        FLASH_CMD=("${FLASH_BASE_CMD[@]}")
        if [[ ${WATCHDOG_RESET} -eq 1 ]]; then
            FLASH_CMD+=(--reset-type watchdog-reset)
        fi
        if [[ ${#EXTRA_ARGS[@]} -gt 0 ]]; then
            FLASH_CMD+=("${EXTRA_ARGS[@]}")
        fi

        run_flash "${FLASH_CMD[@]}"
    fi
    echo "OK   flash ${BUILD_DIR#"${ROOT_DIR}"/} port=${PORT:-auto} (${SECONDS}s)"
fi

if [[ ${RUN_MONITOR} -eq 1 ]]; then
    MON_CMD=(west espressif monitor)
    if [[ -n "${PORT}" ]]; then
        MON_CMD+=(-p "${PORT}")
    fi

    echo "Serial monitor (Ctrl+] to exit)"
    # west espressif monitor looks up the build in the current working directory
    (cd "${BUILD_DIR}" && "${MON_CMD[@]}")
fi
