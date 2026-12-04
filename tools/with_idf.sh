#!/usr/bin/env bash
# Run a command in this project's isolated ESP-IDF environment.
set -euo pipefail

UNITREE_IDF_PATH="${UNITREE_IDF_PATH:-${HOME}/esp/esp-idf-v5.5.6}"
export IDF_TOOLS_PATH="${UNITREE_IDF_TOOLS_PATH:-${HOME}/.espressif}"
export PYTHONNOUSERSITE=1
export IDF_CCACHE_ENABLE=1

if [[ ! -f "${UNITREE_IDF_PATH}/export.sh" ]]; then
    printf 'ESP-IDF v5.5.6 not found: %s\n' "${UNITREE_IDF_PATH}" >&2
    exit 1
fi
UNITREE_IDF_TAG="$(git -C "${UNITREE_IDF_PATH}" describe --tags --exact-match 2>/dev/null || true)"
if [[ "${UNITREE_IDF_TAG}" != "v5.5.6" ]]; then
    printf 'Expected SDK tag v5.5.6, found: %s\n' "${UNITREE_IDF_TAG:-untagged}" >&2
    exit 1
fi

# This only changes the child process; the caller's Python and shell stay intact.
source "${UNITREE_IDF_PATH}/export.sh" >/dev/null
if [[ "$#" -eq 0 ]]; then
    set -- idf.py --version
fi
exec "$@"
