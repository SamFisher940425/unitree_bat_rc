#!/usr/bin/env bash
set -euo pipefail

task_root="$(CDPATH= cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$task_root"
export IDF_PY_BUILD_JOBS="${IDF_PY_BUILD_JOBS:-8}"

./tools/with_idf.sh idf.py -C firmware build
mkdir -p tmp/tests
gcc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I firmware/main firmware/main/control_model.c tests/test_control_model.c -o tmp/tests/test_control_model
./tmp/tests/test_control_model
gcc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I firmware/main firmware/main/ota_policy.c tests/test_ota_policy.c -o tmp/tests/test_ota_policy
./tmp/tests/test_ota_policy firmware/build/unitree_bat_rc.bin
gcc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I firmware/main firmware/main/socket_address.c tests/test_socket_address.c -o tmp/tests/test_socket_address
./tmp/tests/test_socket_address
python3 -m unittest discover -s tests -p test_api_client.py -v
python3 -m unittest discover -s tests -p test_flash_baseline.py -v
python3 tools/check_hardware_netlists.py
sha256sum -c hardware/sources.sha256
./tools/with_idf.sh python tools/check_build.py --output docs/validation/final_build_results.json

# No flash/erase/eFuse/serial/USB command, nor a real device HTTP request, occurs here.
