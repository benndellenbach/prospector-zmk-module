#!/bin/bash
# One profile for a computer with two systems, over simulated Bluetooth, with both halves and a phone. From a ZMK
# workspace with tools/bsim built: modules/prospector-zmk-module/tests/two_systems/run.sh
set -e
here=$(cd "$(dirname "$0")" && pwd); out=$PWD/build/two_systems; export BSIM_OUT_PATH=${BSIM_OUT_PATH:-$PWD/tools/bsim} BSIM_COMPONENTS_PATH=${BSIM_COMPONENTS_PATH:-$PWD/tools/bsim/components}
export ZEPHYR_BASE=$PWD/zephyr; mod=$(cd "$here/../.." && pwd); mkdir -p "$out"
fail() { grep -m12 "error\|Error\|undefined" "$out/$1.log"; exit 1; }
z() { n=$1; shift; west build -p auto -s zmk/app -d "$out/$n" -b nrf52_bsim//zmk_test_mock -- -DZMK_CONFIG="$here" -DZMK_EXTRA_MODULES="$mod" "$@" >"$out/$n.log" 2>&1 || fail $n; }
plain="-DZEPHYR_MODULES=$(for p in $(west list -f '{path}' hal_nordic cmsis cmsis_6 nrf_hw_models mbedtls 2>/dev/null); do printf '%s;' "$PWD/$p"; done)"; plain=${plain%;}
h() { { cmake -GNinja "-B$out/$1" "-S$here/host" -DBOARD=nrf52_bsim "$plain" $2 && ninja -C "$out/$1"; } >"$out/$1.log" 2>&1 || fail $1; }
if [ -n "$ONLY_HOSTS" ]; then h system1 "-DCONFIG_BT_PRIVACY=y"; h system2; ONLY_RUN=1; fi
if [ -z "$ONLY_RUN" ]; then
	# Like Windows the first system hands out a key for private addresses, like Linux the second does not.
	[ -n "$ONLY_DONGLE" ] || { h system1 "-DCONFIG_BT_PRIVACY=y"; h system2; for i in 1 2; do z half$i -DEXTRA_DTC_OVERLAY_FILE="$here/peripheral$i.overlay"; done; }
	z dongle -DEXTRA_CONF_FILE="$here/dongle.conf" -DCONFIG_ZMK_SPLIT_ROLE_CENTRAL=y
	z old -DEXTRA_CONF_FILE="$here/dongle.conf;$here/old.conf" -DCONFIG_ZMK_SPLIT_ROLE_CENTRAL=y -DEXTRA_DTC_OVERLAY_FILE="$here/again.overlay"
	z again -DEXTRA_CONF_FILE="$here/dongle.conf" -DCONFIG_ZMK_SPLIT_ROLE_CENTRAL=y -DEXTRA_DTC_OVERLAY_FILE="$here/again.overlay"
fi
cd "$BSIM_OUT_PATH/bin"
for n in dongle old again half1 half2; do cp "$out/$n/zephyr/zmk.exe" tts_$n; done; cp "$out/system1/zephyr/zephyr.exe" tts_1; cp "$out/system2/zephyr/zephyr.exe" tts_2; cp tts_2 tts_3
# SWAP=1: the one with the key for private addresses is paired second.
[ -z "$SWAP" ] || { cp tts_1 tts_t; cp tts_2 tts_1; cp tts_t tts_2; }
go() { # name, dongle, seconds, -flash_erase or nothing. Flash is a file, so the second run is everything switched on again.
	s=tts$$$1; ./tts_$2 -s=$s -d=0 -flash="$out/dongle.bin" $4 >"$out/$1_dongle.txt" 2>&1 &
	for i in 1 2 3; do ./tts_$i -s=$s -d=$i -flash="$out/host$i.bin" $4 >"$out/$1_host$i.txt" 2>&1 & done
	for i in 1 2; do ./tts_half$i -s=$s -d=$((3+i)) -flash="$out/half$i.bin" $4 >"$out/$1_half$i.txt" 2>&1 & done
	timeout 900 ./bs_2G4_phy_v1 -s=$s -D=6 -sim_length=${3}e6 >"$out/phy.txt" 2>&1 || true; wait; }
go first dongle ${FIRST:-213} -flash_erase; [ -z "$FIRST" ] || exit 0
go second again 181
# Back to firmware without this, which only knows the first system, and forward again.
go old old 30; go third again 181; CUT=1 go cut again 30
python3 "$here/check.py" "$out"
