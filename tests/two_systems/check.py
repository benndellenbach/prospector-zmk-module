import re, sys
o = sys.argv[1]; bad = 0
def is_(what, ok):
    global bad; print("ok  " if ok else "FAIL", what); bad += not ok
for run, begin in (("first", 32000), ("second", 0), ("third", 0)):
    print(run + (": new" if begin else ": everything switched off and on again"))
    t = {i: open(f"{o}/{run}_host{i}.txt", errors="replace").read() for i in (1, 2, 3)}
    if begin:
        is_("first system paired", "paired, kept 1" in t[1])
        is_("nobody gets in at the second address before the key", "nothing to pair with yet" in t[2])
        is_("second system paired", "paired, kept 1" in t[2]); is_("phone paired", "paired, kept 1" in t[3])
    else:
        is_("nobody had to pair again", not any("paired, kept" in x for x in t.values()) and all("already paired" in x for x in t.values()))
    is_("both systems have the same address", re.findall(r"address ends in (\w\w)", t[1]) == re.findall(r"address ends in (\w\w)", t[2]) == ["01"])
    is_("the phone stayed connected", t[3].count("connected after") == 1 and "left" not in t[3])
    is_("no refusals or drops", not re.search("SECURITY FAILED|DROPPED|NOT CONNECTED|TOO EARLY", "".join(t.values())))
    slow, short, n = [], [], 0
    for i in range(20):
        me = i % 2 + 1; a, b = begin + i * 9000 + 1000, begin + (i + 1) * 9000
        say = [(int(x), y) for x, y in re.findall(rf"HOST {me} +(\d+) ([^\n]*)", t[me]) if a <= int(x) <= b]
        up = [x for x, y in say if y.startswith("listening 0")]
        if not up: short.append(f"turn {i}: nothing"); continue
        n += 1; slow.append(int(next(y for x, y in say if y.startswith("connected after")).split()[-1]))
        since = up[0] + 300; span = (b - 100 - since) / 1000
        A, B = (sum(y == "key " + k and x >= since for x, y in say) for k in "AB")
        if abs(A - span * 2) > 1.6 or abs(B - span) > 1.6: short.append(f"turn {i}: {A} of {span*2:.1f} and {B} of {span:.1f} in {span:.1f} s")
        other = 3 - me
        if [y for x, y in re.findall(rf"HOST {other} +(\d+) (key .)", t[other]) if a <= int(x) <= b]: short.append(f"turn {i}: keys to the other system")
    is_(f"restarts where the right system connected: {n} of 20", n == 20)
    if slow: print(f"     connected after {min(slow)} to {max(slow)} ms, on average {sum(slow)//len(slow)}")
    is_("every key of both halves arrived" + ("" if not short else ": " + "; ".join(short)), not short)
old = open(o + "/old_host1.txt", errors="replace").read()
print("older firmware in between"); is_("the first system still works", "listening 0" in old and "key A" in old and "SECURITY" not in old)
print("the power goes without a goodbye")
cut = {i: open(f"{o}/cut_host{i}.txt", errors="replace").read() for i in (1, 2, 3)}
ms = re.findall(r"connected after (\d+)", cut[1])
is_(f"the other system gets in once the keyboard has noticed: after {ms[0] if ms else '-'} ms", "power cut" in cut[2] and "key A" in cut[2] and bool(ms) and "key A" in cut[1] and "left" not in cut[3])
print("FAILED" if bad else "ALL OK"); sys.exit(bad)
