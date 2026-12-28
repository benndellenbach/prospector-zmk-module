#!/bin/bash
# From a ZMK workspace: modules/prospector-zmk-module/tests/edit_more/run.sh
set -e
here=$(cd "$(dirname "$0")" && pwd); build=${BUILD:-build/edit_more}
west build -p auto -s zmk/app -d "$build" -b native_sim//zmk_test_mock -- -DZMK_CONFIG="$here" -DDTS_EXTRA_CPPFLAGS=-DZMK_BEHAVIORS_KEEP_ALL -DZMK_EXTRA_MODULES="$(cd "$here/../.." && pwd)" >"${build//\//_}.log" 2>&1 || { grep -m5 "error" "${build//\//_}.log"; exit 1; }
rm -f "$build/flash.bin"
"$build/zephyr/zmk.exe" -flash="$build/flash.bin" 2>&1 | tee "$build/first.txt" | grep -a "^ok\|^FAIL\|^ALL\|^PAGE\|rror"
SECOND=1 "$build/zephyr/zmk.exe" -flash="$build/flash.bin" 2>&1 | tee "$build/second.txt" | grep -a "^ok\|^FAIL\|^ALL\|rror"
