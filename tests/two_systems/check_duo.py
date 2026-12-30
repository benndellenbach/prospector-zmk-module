import re, sys
o = sys.argv[1]; bad = 0
def is_(what, ok):
    global bad; print("ok  " if ok else "FAIL", what); bad += not ok
def st(t): return [(int(x), int(a, 16), int(b, 16), int(n, 16), int(p, 16), int(l)) for x, a, b, n, p, l in
                   re.findall(r"HOST 3 +(\d+) status A (\w+) B (\w+) now (\w+) pairing (\w+) left (\d+)", t)]
for run, begin in (("duo", 50000), ("duoagain", 3000)):
    first = run == "duo"; print("two computers with two systems each" + (": new" if first else ": everything switched off and on again"))
    t = {i: open(f"{o}/{run}_host{i}.txt", errors="replace").read() for i in (1, 2, 3, 6, 7, 8)}
    say = {i: [(int(x), y) for x, y in re.findall(rf"HOST {i} +(\d+) ([^\n]*)", t[i])] for i in t}
    last = begin + 16 * 8000
    if first: is_("all four systems and the phone paired", all("paired, kept 1" in t[i] for i in (1, 2, 3, 6, 7)))
    else: is_("nobody had to pair again", not any("paired, kept" in x for x in t.values()) and all("already paired" in t[i] for i in (1, 2, 3, 6, 7)))
    is_("the phone stayed connected", t[3].count("connected after") == 1 and "left 0x" not in t[3])
    before = [y for i in t for x, y in say[i] if x < last]
    is_("no refusals or drops", not [y for y in before if re.search("SECURITY FAILED|DROPPED|NOT CONNECTED|REFUSED|SHORT", y)])
    good, slow, wrong = 0, [], []
    for i in range(16):
        me = (1, 6, 2, 7)[i % 4]; a, b = begin + i * 8000 + 1000, begin + (i + 1) * 8000
        up = [x for x, y in say[me] if a <= x <= b and y.startswith("listening 0")]
        if not up: wrong.append(f"turn {i}: nothing"); continue
        good += 1; slow += [int(y.split()[-1]) for x, y in say[me] if a <= x <= b and y.startswith("connected after")]
        since = up[0] + 300; span = (b - 100 - since) / 1000
        A, B = (sum(y == "key " + k and since <= x <= b - 100 for x, y in say[me]) for k in "AB")
        if abs(A - span * 2) > 1.6 or abs(B - span) > 1.6: wrong.append(f"turn {i}: {A} of {span*2:.1f} and {B} of {span:.1f}")
        if [1 for j in t if j not in (me, 3) for x, y in say[j] if a <= x <= b and y.startswith("key ")]: wrong.append(f"turn {i}: keys to another system")
        s = [v for v in st(t[3]) if a <= v[0] <= b]
        prof = 0 if me < 3 else 2
        if not s or s[0][1:3] != (13 if s and s[0][1] & 8 else 5 | (s[0][1] if s else 0), 5) or bool(s[0][3] >> prof & 1) != (me in (2, 7)): wrong.append(f"turn {i}: Tandem was told {s}")
    is_(f"restarts where the right system connected: {good} of 16", good == 16)
    if slow: print(f"     connected after {min(slow)} to {max(slow)} ms, on average {sum(slow)//len(slow)}")
    is_("every key arrived, only there, and Tandem knew which system" + ("" if not wrong else ": " + "; ".join(wrong)), not wrong)
    if not first: continue
    def between(i, a, b): return [y for x, y in say[i] if last + a <= x < last + b]
    def told(a, b): return [v[1:] for v in st(t[3]) if last + a <= v[0] < last + b]
    has = lambda i, a, b, w: any(w in y for y in between(i, a, b))
    print("forgetting one of the two")
    is_("Tandem asked for the first pairings and saw them done", [v[4] for v in st(t[3]) if v[0] < 50000] == [0x21, 0x22, 0x02])
    is_("B forgotten, A still connects and gets keys", not told(500, 5000)[0][1] & 1 and has(1, 0, 8000, "listening 0") and has(1, 2000, 8000, "key A"))
    is_("B does not get in any more", has(2, 9000, 13000, "NOT CONNECTED"))
    is_("B paired again", has(2, 16500, 25000, "paired, kept 1") and has(2, 17000, 25000, "key A") and told(24000, 25500)[0][3] == 2)
    is_("A forgotten, B still connects", not told(25500, 28000)[0][0] & 1 and has(2, 29000, 32500, "listening 0"))
    is_("A does not get in any more", not has(1, 26500, 30000, "listening"))
    is_("A paired again", has(1, 32500, 41000, "paired, kept 1") and has(1, 33000, 40500, "key A") and told(40500, 41800)[0][:2] == (told(40500, 41800)[0][0] | 1, 5))
    print("what can go wrong")
    is_("another computer is sent away, and Tandem hears why", told(49500, 50500)[0][3] == 4 and told(49500, 50500)[0][1] & 1 == 0 or told(49500, 50500)[0][3] == 4)
    is_("nobody came: time ran out", told(72500, 73400)[0][3:] == (3, 0))
    is_("not for the phone's or an empty profile", told(73400, 74500)[0][3] & 0xF == 5 and "REFUSED" in t[3])
print("FAILED" if bad else "ALL OK"); sys.exit(bad)
