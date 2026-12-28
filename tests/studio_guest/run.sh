#!/bin/bash
# Editing from the phone while the computer is typed to, over simulated Bluetooth (BabbleSim, see ZMK's
# tests/ble). From a ZMK workspace with tools/bsim built: modules/prospector-zmk-module/tests/studio_guest/run.sh
set -e
here=$(cd "$(dirname "$0")" && pwd); out=$PWD/build/studio_guest; export BSIM_OUT_PATH=${BSIM_OUT_PATH:-$PWD/tools/bsim} BSIM_COMPONENTS_PATH=${BSIM_COMPONENTS_PATH:-$PWD/tools/bsim/components}
export ZEPHYR_BASE=$PWD/zephyr
mkdir -p "$out"
b() { west build -p auto "$@" >"$out/$n.log" 2>&1 || { grep -m8 "error\|Error" "$out/$n.log"; exit 1; }; }
# Plain Zephyr programs: without the keyboard modules of the workspace.
plain="-DZEPHYR_MODULES=$(for p in $(west list -f '{path}' hal_nordic cmsis cmsis_6 nrf_hw_models mbedtls 2>/dev/null); do printf '%s;' "$PWD/$p"; done)"
plain=${plain%;}
p() { rm -rf "$out/$n"; { cmake -GNinja "-B$out/$n" "-S$1" -DBOARD=nrf52_bsim "$plain" && ninja -C "$out/$n"; } >"$out/$n.log" 2>&1 || { grep -m8 "error\|Error" "$out/$n.log"; exit 1; }; }
[ -n "$ONLY_DONGLE$ONLY_RUN" ] || { n=computer; p "$PWD/zmk/app/tests/ble/central"
n=phone; p "$here/phone"; }
[ -n "$ONLY_RUN" ] || { n=dongle; b -s zmk/app -d "$out/dongle" -b nrf52_bsim//zmk_test_mock -- -DZMK_CONFIG="$here" -DZMK_EXTRA_MODULES="$(cd "$here/../.." && pwd)"; }
cd "$BSIM_OUT_PATH/bin"; cp "$out/computer/zephyr/zephyr.exe" tsg_computer; cp "$out/phone/zephyr/zephyr.exe" tsg_phone; cp "$out/dongle/zephyr/zmk.exe" tsg_dongle
s=tsg$$
./tsg_dongle -s=$s -d=0 >"$out/dongle.txt" 2>&1 & ./tsg_computer -s=$s -d=1 >"$out/computer.txt" 2>&1 & ./tsg_phone -s=$s -d=2 >"$out/phone.txt" 2>&1 &
timeout 500 ./bs_2G4_phy_v1 -s=$s -D=3 -sim_length=200e6 >"$out/phy.txt" 2>&1 || true
wait
python3 - "$out" <<'P'
import re,sys
o=sys.argv[1]; phone=open(o+"/phone.txt",errors="replace").read(); computer=open(o+"/computer.txt",errors="replace").read(); bad=0
def is_(what,ok):
    global bad; print("ok  " if ok else "FAIL",what); bad+=not ok
def answers(what,n): is_(f"{what}: {'answered' if n else 'no answer'}",re.search(re.escape(what)+rf": {n} answer",phone))
answers("typed to, as before",1); answers("not asked to edit",0); answers("editing, device",1); answers("editing, keymap",1)
is_("ten keymaps in a row","ten more keymaps" in phone and "MISSED" not in phone)
answers("done editing",0); answers("again",1); answers("silent for longer than allowed",0); answers("back, not asked",0); answers("back, editing",1)
is_("ten visits, one after the other: %d answered"%len(re.findall(r"visit \d+: 1 answer",phone)),len(re.findall(r"visit \d+: 1 answer",phone))==10)
is_("the output never changed while editing",set(re.findall(r"status: profile (\d) output (\d)",phone))=={("0","1")})
t=[float(a)*60+float(b) for a,b in re.findall(r"@00:(\d\d):([\d.]+)[^\n]*payload\n\S+ \S+\s+00 00 04 ",computer)]
for a,b,what in ((22.5,41,"while the phone edits"),(41.5,43.5,"after it left in the middle of an answer"),(49,60,"with the phone back")):
    n=sum(a<=x<b for x in t); is_(f"the computer gets every key {what}: {n} of {round((b-a)*2)}",abs(n-(b-a)*2)<=1)
print("FAILED" if bad else "ALL OK"); sys.exit(bad)
P
