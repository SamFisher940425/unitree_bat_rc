#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Initial programming of new boards, using Windows esptool from WSL.
set -euo pipefail
readonly firmware_version='0.2.6-dev'

usage() {
    cat <<EOF
Usage:
  bash tools/flash_baseline_wsl.sh --list-ports
  bash tools/flash_baseline_wsl.sh COM5 --dry-run
  bash tools/flash_baseline_wsl.sh COM5

Writes the preserved ${firmware_version} initial image set, including initial OTA data.
Enter ROM download mode with H6 before running. Power-cycle with H6 removed
after success. This is an initial-programming command, not a field OTA update.
EOF
}

fail() { printf 'ERROR: %s\n' "$*" >&2; exit 2; }

if [[ "${1:-}" == '--help' || "${1:-}" == '-h' ]]; then
    usage
    exit 0
fi
[[ $# -ge 1 && $# -le 2 ]] || { usage >&2; exit 2; }
dry_run=false
if [[ "${1}" == '--list-ports' ]]; then
    [[ $# -eq 1 ]] || fail '--list-ports takes no other arguments'
else
    port="${1^^}"
    [[ "$port" =~ ^COM[1-9][0-9]*$ ]] || fail 'Use a Windows COM port, for example COM5'
    if [[ $# -eq 2 ]]; then
        [[ "$2" == '--dry-run' ]] || fail 'The only optional argument is --dry-run'
        dry_run=true
    fi
fi

win_python="${BAT_RC_WINDOWS_PYTHON:-}"
if [[ -z "$win_python" ]]; then
    command -v cmd.exe >/dev/null || fail 'Set BAT_RC_WINDOWS_PYTHON to the Windows Python path in WSL'
    win_profile="$(cmd.exe /c 'echo %USERPROFILE%' 2>/dev/null | tr -d '\r')"
    [[ -n "$win_profile" ]] || fail 'Could not locate the Windows user profile'
    win_python="$(wslpath -u "$win_profile")/.espressif/python_env/unitree_bat_rc_py312/Scripts/python.exe"
fi
[[ -x "$win_python" ]] || fail "Windows Python not found: $win_python"
if [[ "$1" == '--list-ports' ]]; then
    exec "$win_python" -m serial.tools.list_ports -v
fi

task_root="$(CDPATH= cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
package="$task_root/output/firmware/$firmware_version"
app_image="unitree_bat_rc-$firmware_version.bin"
command -v wslpath >/dev/null || fail 'wslpath is required; run this script in WSL'
baud="${BAT_RC_FLASH_BAUD:-460800}"
[[ "$baud" =~ ^[1-9][0-9]*$ ]] || fail 'BAT_RC_FLASH_BAUD must be a positive integer'

python3 - "$task_root" "$firmware_version" <<'PY'
from pathlib import Path
import hashlib
import json
import sys

root = Path(sys.argv[1]).resolve()
version = sys.argv[2]
package = (root / 'output/firmware' / version).resolve()
manifest = json.loads((root / 'firmware/releases' / version / 'manifest.json').read_text())
expected = {'bootloader.bin': '0x0', 'partition-table.bin': '0x8000',
            'ota_data_initial.bin': '0xd000', f'unitree_bat_rc-{version}.bin': '0x10000'}
if not package.is_relative_to(root) or manifest['firmware_version'] != version or manifest['target'] != 'esp32c3':
    raise SystemExit('ERROR: Unexpected baseline package or target')
artifacts = manifest['artifacts']
if len(artifacts) != 4 or {a['file']: a['initial_blank_board_offset'] for a in artifacts} != expected:
    raise SystemExit('ERROR: Unexpected initial flash layout')
for artifact in artifacts:
    path = (package / artifact['file']).resolve()
    if not path.is_relative_to(package):
        raise SystemExit('ERROR: Image path escapes the baseline package')
    data = path.read_bytes()
    if len(data) != artifact['bytes'] or hashlib.sha256(data).hexdigest() != artifact['sha256']:
        raise SystemExit('ERROR: Baseline image size/SHA256 mismatch: ' + artifact['file'])
    if artifact['file'].startswith('unitree_bat_rc-'):
        if data[48:80].split(b'\0', 1)[0] != version.encode('ascii'):
            raise SystemExit('ERROR: Application version does not match the baseline')
print(f'PASS: preserved {version} images, offsets and SHA256 match')
PY

version="$("$win_python" -m esptool version | tr -d '\r' | tail -n 1)"
[[ "$version" == '4.14.0' ]] || fail "Expected esptool 4.14.0, found: $version"
command=("$win_python" -m esptool --chip esp32c3 --port "$port" --baud "$baud"
    --before no_reset --after no_reset write_flash
    --flash_mode dio --flash_size 4MB --flash_freq 80m
    0x0 "$(wslpath -w "$package/bootloader.bin")"
    0x8000 "$(wslpath -w "$package/partition-table.bin")"
    0xd000 "$(wslpath -w "$package/ota_data_initial.bin")"
    0x10000 "$(wslpath -w "$package/$app_image")")
printf 'Initial programming command:'
printf ' %q' "${command[@]}"
printf '\n'
if "$dry_run"; then
    printf 'DRY RUN: no device opened; nothing written.\n'
    exit 0
fi
exec "${command[@]}"
