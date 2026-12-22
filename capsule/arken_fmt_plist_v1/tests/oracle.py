#!/usr/bin/env python3
"""Differential proof of arken_fmt_plist_v1 against Python's plistlib. Manual tool: nothing here
runs in CTest.

  python3 -I oracle.py TEST_EXECUTABLE CORPUS_DIRECTORY [GENERATED_DOCUMENTS]

CORPUS_DIRECTORY holds shallow clones of public repositories (listed in NOTES.md); every file with
a property list extension or a bplist signature is read by both implementations.
"""
import collections, datetime, math, pathlib, plistlib, random, re, struct, subprocess, sys
from decimal import Decimal

EXE, CORPUS = sys.argv[1], pathlib.Path(sys.argv[2])
COUNT = int(sys.argv[3]) if len(sys.argv) > 3 else 20000
XML, BINARY = plistlib.FMT_XML, plistlib.FMT_BINARY
NAMES = re.compile(r"\.(plist|bplist|tm\w+|entitlements|xcprivacy|itermcolors|mobileconfig|stringsdict|strings)$", re.I)
EPOCH = datetime.datetime(2001, 1, 1)
problems = []


def batch(jobs):
    """[(to, options, bytes)] -> [(code, bytes)]"""
    blob = b"".join(f"{to} {o or '-'} {len(s)}\n".encode() + s for to, o, s in jobs)
    out = subprocess.run([EXE, "--batch"], input=blob, stdout=subprocess.PIPE, check=True).stdout
    results, at = [], 0
    while at < len(out):
        end = out.index(b"\n", at)
        code, size = out[at:end].split()
        at = end + 1 + int(size)
        results.append((code.decode(), out[end + 1:at]))
    assert len(results) == len(jobs)
    return results


def moment(d):
    """A date as the double a binary property list holds, after rounding to the microsecond."""
    return f"D{(d - EPOCH).total_seconds()!r}\n"


def dump(v):
    """The same typed text as Dump() in plist_tests.cpp, except for dates."""
    if v is None: return "N\n"
    if v is True: return "T\n"
    if v is False: return "F\n"
    if isinstance(v, plistlib.UID): return "{1\nK" + b"CF$UID".hex() + f"\nI{v.data}\n"
    if isinstance(v, int): return f"I{v}\n"
    if isinstance(v, float): return "Rnan\n" if math.isnan(v) else "R" + struct.pack(">d", v).hex() + "\n"
    if isinstance(v, str): return "S" + v.encode().hex() + "\n"
    if isinstance(v, bytes): return "B" + v.hex() + "\n"
    if isinstance(v, datetime.datetime): return moment(v)
    if isinstance(v, list): return f"[{len(v)}\n" + "".join(map(dump, v))
    return f"{{{len(v)}\n" + "".join("K" + k.encode().hex() + "\n" + dump(x) for k, x in v.items())


def normal(text):
    """Our dump with dates spelt as dump() spells them."""
    def date(m):
        whole, _, fraction = m[1].partition(".")
        d = datetime.datetime.fromisoformat(whole)
        if fraction: d += datetime.timedelta(microseconds=int((Decimal("0." + fraction) * 1000000).to_integral_value()))
        return moment(d)
    return re.sub(r"^D(.*)Z\n", date, text.decode(), flags=re.M)


def python(data):
    try:
        return plistlib.loads(data), None
    except Exception as error:
        return None, type(error).__name__ + ": " + str(error)[:60]


def corpus():
    files = []
    for path in sorted(CORPUS.rglob("*")):
        if not path.is_file() or path.is_symlink() or ".git" in path.parts: continue
        with open(path, "rb") as f: head = f.read(8)
        if head[:6] == b"bplist" or NAMES.search(path.name): files.append((path, path.read_bytes()))
    results = batch([("dump", "last,replace", data) for _, data in files])
    strict = batch([("dump", "", data) for _, data in files])
    tally, both = collections.Counter(), []
    for (path, data), (code, text), (strictly, _) in zip(files, results, strict):
        value, error = python(data)
        kind = "binary" if data[:6] == b"bplist" else "xml/text"
        name = path.relative_to(CORPUS)
        if code in ("unsupported_encoding", "invalid_trailer"): print("  note:", name, code)
        if strictly != code: tally[f"{kind} {strictly} without duplicate_keys=last,lone_surrogates=replace"] += 1
        if code == "none" and error is None:
            same = normal(text) == dump(value)
            tally[f"{kind} equal" if same else f"{kind} DIFFERENT"] += 1
            if same: both.append((name, data, value))
            else: problems.append(("different", str(name)))
        elif code != "none" and error is not None: tally[f"{kind} rejected by both ({code})"] += 1
        else:
            tally[f"{kind} ours={code} plistlib={error}"] += 1
            print("  verdict:", name, code, "|", error)
    for line, n in sorted(tally.items()): print(f"{n:6} {line}")
    # Everything both accept is re-written in both flavours and read back by plistlib.
    counts = collections.Counter()
    for to, fmt in (("xml", XML), ("binary", BINARY)):
        for (name, source, value), (code, data) in zip(both, batch([(to, "last", d) for _, d, _ in both])):
            compare(to, fmt, name, value, code, data, counts, source)
    print("corpus rewritten:", dict(counts))


def plain(v):
    """UID objects as dictionaries (what XML holds)."""
    if isinstance(v, plistlib.UID): return {"CF$UID": v.data}
    if isinstance(v, list): return [plain(x) for x in v]
    if isinstance(v, dict): return {k: plain(x) for k, x in v.items()}
    if isinstance(v, datetime.datetime): return v.replace(microsecond=0)
    return v


def compare(to, fmt, name, value, code, data, counts, source=None):
    if code != "none":
        counts[f"{to} {code}"] += 1
        try:
            plistlib.dumps(plain(value) if to == "xml" else value, fmt=fmt, sort_keys=False)
            problems.append((to, str(name), code))
        except Exception: pass
        return
    back, error = python(data)
    expected = plain(value) if to == "xml" else value
    if error or dump(back) != dump(expected):
        problems.append((to, str(name), error or "read back differently"))
        return
    counts[f"{to} read back equal"] += 1
    if source is not None and source[:6] == b"bplist" and to == "binary":
        counts["binary byte-identical to the original file" if data == source else "binary not identical to the original file"] += 1
    try: theirs = plistlib.dumps(expected, fmt=fmt, sort_keys=False)
    except Exception: return
    counts[f"{to} byte-identical to plistlib" if theirs == data else f"{to} other bytes"] += 1


def generate(rng, depth=0):
    kind = rng.randrange(12 if depth < 5 else 8)
    if kind == 0: return rng.choice([True, False])
    if kind == 1: return rng.choice([rng.randrange(-300, 300), rng.getrandbits(64), -rng.getrandbits(63), rng.getrandbits(32), 2**63, -2**63])
    # No -0.0: plistlib stores it as 0.0 when both occur.
    if kind == 2: return rng.choice([struct.unpack(">d", rng.randbytes(8))[0], rng.random(), float(rng.randrange(1, 100)), 1e16, 1e-5])
    if kind in (3, 4):
        alphabet = rng.choice(["abc <>&\"'\n\t", "a\u00e9\u20ac\U0001f600\u0800\uffff"[:rng.randrange(2, 6)]])
        return "".join(rng.choice(alphabet) for _ in range(rng.choice([0, 1, 5, 14, 15, 16, 40, 300])))
    if kind == 5: return rng.randbytes(rng.choice([0, 1, 2, 3, 14, 15, 50, 51, 52, 57, 58, 300]))
    if kind == 6: return EPOCH + datetime.timedelta(seconds=rng.randrange(-60000000000, 200000000000), microseconds=rng.choice([0, 0, 500000, rng.randrange(1000000)]))
    if kind == 7: return plistlib.UID(rng.choice([0, 255, 256, 65536, 2**32, 2**64 - 1]))
    size = rng.choice([0, 1, 2, 5, 14, 15, 20]) if depth < 3 else rng.randrange(3)
    if kind < 10: return [generate(rng, depth + 1) for _ in range(size)]
    return {f"{rng.choice('kKé')}{rng.randrange(1000)}": generate(rng, depth + 1) for _ in range(size)}


def generated():
    rng, counts = random.Random(20261222), collections.Counter()
    values = [generate(rng) for _ in range(COUNT)]
    for source in (BINARY, XML):
        held = values if source == BINARY else [plain(v) for v in values]
        blobs = [plistlib.dumps(v, fmt=source, sort_keys=False) for v in held]
        for v, (code, text) in zip(held, batch([("dump", "", b) for b in blobs])):
            if code != "none" or normal(text) != dump(v): problems.append(("generated", source.name, code, repr(v)[:200]))
            else: counts[f"{source.name} read equal"] += 1
        for to, fmt in (("xml", XML), ("binary", BINARY)):
            for i, (v, (code, data)) in enumerate(zip(held, batch([(to, "", b) for b in blobs]))):
                # {"CF$UID": n} read from XML is written as a UID.
                compare(to, fmt, i, values_with_uid(v) if to == "binary" else v, code, data, counts)
    print("generated:", dict(counts))


def values_with_uid(v):
    if isinstance(v, list): return [values_with_uid(x) for x in v]
    if isinstance(v, dict):
        if len(v) == 1 and type(v.get("CF$UID")) is int: return plistlib.UID(v["CF$UID"])
        return {k: values_with_uid(x) for k, x in v.items()}
    return v


def mutated():
    """Mutated files: whatever plistlib and this capsule both accept must be equal."""
    rng, jobs, counts = random.Random(7), [], collections.Counter()
    seeds = [plistlib.dumps(plain(generate(rng)) if f == XML else generate(rng), fmt=f, sort_keys=False) for f in (XML, BINARY) for _ in range(300)]
    seeds = [s for s in seeds if len(s) < 5000]
    for _ in range(COUNT):
        data = bytearray(rng.choice(seeds))
        for _ in range(rng.randrange(1, 4)): data[rng.randrange(len(data))] = rng.choice([rng.randrange(256), rng.randrange(16), 0x3c])
        jobs.append(("dump", "last", bytes(data)))
    verdicts = collections.Counter()
    for (_, _, data), (code, text) in zip(jobs, batch(jobs)):
        value, error = python(data)
        kind = "binary" if data[:6] == b"bplist" else "xml"
        if code == "none" and error is None:
            try: same = normal(text) == dump(value)
            except (AttributeError, RecursionError, UnicodeError): same = True
            counts[f"{kind} both accept"] += 1
            if not same: problems.append(("mutated", data[:3000]))
        elif (code == "none") != (error is None): verdicts[f"{kind} ours={code} plistlib={(error or 'accepts')[:40]}"] += 1
        else: counts[f"{kind} both reject"] += 1
    print("mutated:", dict(counts))
    for line, n in verdicts.most_common(40): print(f"{n:6} {line}")


corpus()
generated()
mutated()
print("PROBLEMS:", len(problems))
for p in problems[:15]: print(" ", p)
sys.exit(bool(problems))
