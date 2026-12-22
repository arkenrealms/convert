#!/usr/bin/env python3
"""Differential oracle against CPython's codecs, and accuracy of detection over labelled files.

usage: python3 -I oracle.py <textenc test executable> codecs
       python3 -I oracle.py <textenc test executable> files <list>   (lines: codec TAB path)"""
import random, re, unicodedata, subprocess, sys, collections
from pathlib import Path
exe, mode = sys.argv[1:3]
names = re.findall(r'\{Encoding::\w+,"([^"]+)"', (Path(__file__).resolve().parent.parent / "src/names.inc").read_text())
CODEC = {"windows-874": "cp874", "windows-31j": "cp932", "windows-950": "cp950", "windows-949": "cp949", "us-ascii": "ascii", "ibm1125": "cp1125"}
def codec(n):
    if n in CODEC: return CODEC[n]
    return re.sub(r"^ibm", "cp", n).replace("mac-", "mac_").replace("windows-", "cp").replace("kz-1048", "kz1048").replace("hp-roman8", "hp_roman8")
def ask(lines):
    r = subprocess.run([exe, "--probe"], input="\n".join(lines) + "\n", capture_output=True, text=True, check=True).stdout.splitlines()
    assert len(r) == len(lines), (len(r), len(lines)); return r
if mode == "codecs":
    rng, total = random.Random(7), collections.Counter()
    for name in names:
        c = codec(name); wide = name.startswith("utf-16") or name.startswith("utf-32"); iso = name == "iso-2022-jp"
        # every one-byte and two-byte code, three-byte EUC-JP, sampled GB18030 and UTF codes
        codes = [bytes([a]) for a in range(256)] + [bytes([a, b]) for a in range(256) for b in range(256)]
        if name == "euc-jp": codes += [bytes([0x8F, a, b]) for a in range(0xA0, 256) for b in range(0xA0, 256)]
        if name == "gb18030": codes += [bytes([rng.randrange(0x81, 0xFF), rng.randrange(0x30, 0x3A), rng.randrange(0x81, 0xFF), rng.randrange(0x30, 0x3A)]) for _ in range(200000)] \
            + [bytes([a, b, x, d]) for a in (0x81, 0x82, 0x83, 0x84) for b in range(0x30, 0x3A) for x in range(0x81, 0xFF) for d in range(0x30, 0x3A)]
        if name == "euc-kr": codes += [bytes([0xA4, 0xD4, 0xA4, a, 0xA4, b, 0xA4, t]) for a in range(0xA0, 0xC0) for b in range(0xBE, 0xD5) for t in range(0xA0, 0xD6)]
        if wide or name == "utf-8": codes += [bytes(rng.choice([0, 0, 0xD8, 0xDC, 0x10, rng.randrange(256)]) for _ in range(4)) for _ in range(50000)] \
            + [chr(rng.choice([rng.randrange(0xD800), rng.randrange(0xE000, 0x110000)])).encode(c) for _ in range(20000)] \
            + [bytes([rng.randrange(0xC0, 256)] + [rng.randrange(0x70, 0xC8) for _ in range(rng.randrange(4))]) for _ in range(50000)]
        if iso: codes = [b"\x1b$B" + bytes([a, b]) + b"\x1b(B" for a in range(0x20, 0x80) for b in range(0x20, 0x80)] + [b"\x1b(J" + bytes([a]) for a in range(256)] + codes[:256]
        bad = 0
        for code, line in zip(codes, ask([f"D {name} {x.hex()}" for x in codes])):
            try: want = "ok 0 " + code.decode(c).encode().hex()
            except UnicodeDecodeError: want = None
            if line.startswith("bom_mismatch"): total["swapped marks refused"] += 1; continue
            if (want is None) == line.startswith("ok") or want is not None and line.strip() != want.strip():
                bad += 1
                if bad < 4: print("decode", name, code.hex(), line, want)
        total["decode"] += len(codes); total["decode differences"] += bad
        chars = [chr(x) for x in range(0x10000) if not 0xD800 <= x < 0xE000] + [chr(rng.randrange(0x10000, 0x110000)) for _ in range(5000)]
        # Every representable character in one text; every other one refused, seen as lossy "?".
        good, absent = [], []
        for x in chars:
            try: (absent if len(x.encode(c)) == 8 and name == "euc-kr" else good).append(x)
            except UnicodeEncodeError: absent.append(x)
        for x in {"euc-kr": "\u3164", "iso-2022-jp": "\x0e\x0f\x1b"}.get(name, ""): good.remove(x); absent.append(x)
        if name == "windows-1258": absent = [x for x in absent if not any(m in unicodedata.normalize("NFD", x) for m in "\u0300\u0301\u0303\u0309\u0323")]
        sep = "" if iso else "\n"
        texts = [sep.join(good), "".join(absent)]
        lines = ask([f"E {name} {texts[0].encode().hex()}", f"X {name} {texts[1].encode().hex()}"])
        if not lines[0].startswith("ok"): print("encode refused", name, lines[0]); total["encode differences"] += 1; continue
        if iso: same = bytes.fromhex(lines[0].split(" ")[2]).decode(c) == texts[0]
        else: same = lines[0].split(" ")[2] == texts[0].encode(c).hex()
        if not same: print("encode differs", name); total["encode differences"] += 1
        if absent and lines[1] != f"ok {len(absent)} " + ("?".encode(c) * len(absent)).hex(): print("absent differs", name, lines[1][:60], len(absent)); total["encode differences"] += 1
        total["encode"] += len(chars)
        # Generated text: random runs of representable characters must match in both directions.
        pool = good
        texts = ["".join(rng.choice(pool) if rng.random() < .6 else rng.choice("abc 123\n") for _ in range(rng.randrange(1, 200))) for _ in range(400)]
        if pool:
            for t, e, d in zip(texts, ask([f"E {name} {t.encode().hex()}" for t in texts]), ask([f"D {name} {t.encode(c).hex()}" for t in texts])):
                raw = t.encode(c); total["texts"] += 1
                try: raw.decode(c)
                except UnicodeDecodeError: total["texts Python cannot read back"] += 1; continue
                eg = e.split(" ", 2)[2] if e.startswith("ok") else None
                if d != "ok 0 " + raw.decode(c).encode().hex(): total["text decode differences"] += 1; print("text decode", name, d[:80])
                if eg != raw.hex():
                    if iso and eg and bytes.fromhex(eg).decode(c) == raw.decode(c): total["same text, other escapes"] += 1
                    else: total["text encode differences"] += 1; print("text encode", name)
    print(dict(total))
else:
    items = [l.split("\t") for l in Path(sys.argv[3]).read_text().splitlines()]
    results = ask([f"T {p}" for _, p in items]); tally, per = collections.Counter(), collections.defaultdict(collections.Counter)
    for (label, path), line in zip(items, results):
        error, name, confidence, *rest = line.split(" ")
        raw = Path(path).read_bytes()
        try: want = raw.decode(label)
        except (UnicodeDecodeError, LookupError): tally["label invalid"] += 1; continue
        if error != "none": kind = error
        else:
            try: got = raw.decode(codec(name))
            except UnicodeDecodeError: got = None
            wants = [want]
            for wide in {"shift_jis": ["cp932"], "tis-620": ["cp874"], "tis_620": ["cp874"], "euc_kr": ["cp949"], "gb2312": ["gb18030"], "big5": ["cp950"]}.get(label, []):
                try: wants.append(raw.decode(wide))
                except UnicodeDecodeError: pass
            kind = "right" if got is not None and got.lstrip("\ufeff") in [w.lstrip("\ufeff") for w in wants] else "WRONG"
        tally[kind] += 1; per[label][kind] += 1
        if kind != "right" and "-v" in sys.argv: print(kind, label, path.split("/")[-2:], len(raw), line)
    for l in sorted(per): print(l, dict(per[l]))
    print(dict(tally))
