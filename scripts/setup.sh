#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
VENV_DIR="${ROOT_DIR}/.venv"

CACHE_DIR=""

usage() {
    cat <<EOF
Usage: $(basename "$0") [options]

Initialize the minimal west workspace for ESP32-S31, create .venv, fetch
Espressif modules/blobs, and install minimal Python dependencies.

Options:
      --cache <dir>   Use an existing local workspace as --path-cache for west update.
  -h, --help          Show this help message.
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --cache)
            [[ $# -ge 2 ]] || { echo "Error: --cache requires a directory." >&2; exit 1; }
            CACHE_DIR="$(realpath -m "$2")"
            shift 2
            ;;
        --cache=*)
            CACHE_DIR="$(realpath -m "${1#*=}")"
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "Error: unknown option '$1'." >&2
            usage >&2
            exit 1
            ;;
    esac
done

cd "${ROOT_DIR}"

if ! command -v python3 >/dev/null 2>&1; then
    echo "Error: python3 is not installed." >&2
    exit 1
fi

if [[ ! -d "${VENV_DIR}" ]]; then
    echo "[1/5] Creating virtual environment at ${VENV_DIR}..."
    python3 -m venv "${VENV_DIR}"
else
    echo "[1/5] Using existing virtual environment at ${VENV_DIR}."
fi

if [[ ! -x "${VENV_DIR}/bin/west" ]]; then
    echo "[2/5] Installing west in ${VENV_DIR}..."
    "${VENV_DIR}/bin/pip" install --upgrade pip
    "${VENV_DIR}/bin/pip" install "west>=0.14.0"
else
    echo "[2/5] west is already installed in ${VENV_DIR}."
fi

export PATH="${VENV_DIR}/bin:${PATH}"
unset ZEPHYR_BASE

if [[ ! -d "${ROOT_DIR}/.west" ]]; then
    echo "[3/5] Initializing .west from manifest/west.yml..."
    west init -l manifest
else
    echo "[3/5] .west is already initialized."
fi

echo "[4/5] Updating Zephyr modules and fetching hal_espressif blobs..."
UPDATE_CMD=(west update --narrow)
if [[ -n "${CACHE_DIR}" ]]; then
    UPDATE_CMD+=(--path-cache "${CACHE_DIR}")
fi
"${UPDATE_CMD[@]}"
west blobs fetch hal_espressif

PATCH_DIR="${ROOT_DIR}/patches/zephyr"
if [[ -d "${PATCH_DIR}" ]]; then
    echo "[4b/5] Verifying local Zephyr patches (applied automatically during scripts/build.sh)..."
    for p in "${PATCH_DIR}"/*.patch; do
        [[ -e "${p}" ]] || continue
        if git -C "${ROOT_DIR}/zephyr" apply --reverse --check "${p}" >/dev/null 2>&1; then
            echo "  - already applied: $(basename "${p}")"
        else
            git -C "${ROOT_DIR}/zephyr" apply --check "${p}"
            echo "  - verified clean apply: $(basename "${p}")"
        fi
    done
fi

echo "[5/5] Installing minimal Python dependencies (base, hal_espressif, mcuboot)..."
"${VENV_DIR}/bin/pip" install \
    -r "${ROOT_DIR}/zephyr/scripts/requirements-base.txt" \
    -r "${ROOT_DIR}/modules/hal/espressif/zephyr/requirements.txt" \
    -r "${ROOT_DIR}/bootloader/mcuboot/zephyr/requirements.txt"

echo ""
echo "============================================================"
echo "Setup completed successfully."
echo "Test building dualcore_web_demo for HP + LP cores with:"
echo "  ./scripts/build.sh -c hp dualcore_web_demo"
echo "============================================================"
