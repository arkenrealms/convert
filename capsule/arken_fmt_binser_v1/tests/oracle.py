#!/usr/bin/env python3
"""Independent oracle for arken_fmt_binser_v1 (development only, never a product dependency).

    pip install msgpack cbor2 pymongo
    python3 -I oracle.py <test executable> <corpus directory>

The corpus directory holds shallow clones of cbor/test-vectors, kawanet/msgpack-test-suite,
mongodb/specifications (source/bson-corpus), cbor-wg/cbor-test-vectors and any repository with .bson, .cbor, .dag-cbor or .mp files.
The converter is driven through the executable's --bridge mode; expectations come from the libraries.
"""
import base64, datetime as dt, json, math, pathlib, random, re, subprocess, sys
from collections import Counter

import bson, cbor2, msgpack
from bson import json_util
from bson.binary import Binary
from bson.codec_options import CodecOptions, DatetimeConversion

EXE, CORPUS = sys.argv[1], pathlib.Path(sys.argv[2])
UTC = dt.timezone.utc
problems, counts = [], Counter()


def convert(requests):
    """[(from, to, bytes, "options")] -> [(ok, bytes or code, report)]"""
    if not requests:
        return []
    text = "\n".join(" ".join([f, t, d.hex(), *([o] if o else [])]) for f, t, d, o in requests) + "\n"
    lines = subprocess.run([EXE, "--bridge"], input=text, capture_output=True, text=True, check=True).stdout.splitlines()
    assert len(lines) == len(requests), (len(lines), len(requests))
    out = []
    for line in lines:
        word = line.split(" ")
        out.append((word[0] == "ok", bytes.fromhex(word[1]) if word[0] == "ok" else word[1], dict(w.split("=") for w in word[2:])))
    return out


def check(group, ok, what):
    counts[group + (" ok" if ok else " FAILED")] += 1
    if not ok:
        problems.append(f"{group}: {what}")


def unpack(data):
    return msgpack.unpackb(data, raw=False, strict_map_key=False, timestamp=3)


def same(a, b):
    if isinstance(a, float) and isinstance(b, float):
        return (math.isnan(a) and math.isnan(b)) or (a == b and math.copysign(1, a) == math.copysign(1, b))
    if isinstance(a, dict) and isinstance(b, dict):
        return a.keys() == b.keys() and all(same(v, b[k]) for k, v in a.items())
    if isinstance(a, (list, tuple)) and isinstance(b, (list, tuple)):
        return len(a) == len(b) and all(map(same, a, b))
    return type(a) is type(b) and a == b


def cbor_vectors():
    cases = json.loads((CORPUS / "test-vectors/appendix_a.json").read_text())
    data = [bytes.fromhex(c["hex"]) for c in cases]
    first = convert([("cbor", "cbor", d, "bignums=tag") for d in data])
    for case, source, (ok, out, report) in zip(cases, data, first):
        name = case["hex"]
        if name == "f818":  # RFC 7049 only; RFC 8949 section 3.3 makes this encoding malformed
            check("cbor vectors", not ok, "f818 accepted")
            continue
        if not ok:
            check("cbor vectors", False, f"{name}: {out}")
            continue
        exact = out == source
        if not exact:  # allowed: re-encoding of a non-deterministic or value-mapped form with the same meaning
            a, b = cbor2.loads(source), cbor2.loads(out)
            if "undefined_as_null" in report:
                exact = b is None
            elif "keys_stringified" in report:
                exact = {str(k): v for k, v in a.items()} == b
            elif "encoding_hints_dropped" in report:
                exact = a.value == b
            else:
                exact = same(a, b) and (not case["roundtrip"] or name.startswith("c1"))
        check("cbor vectors", exact, f"{name} -> {out.hex()} {report}")
        counts["cbor vectors byte-identical"] += out == source


def msgpack_suite():
    suite = json.loads((CORPUS / "msgpack-test-suite/dist/msgpack-test-suite.json").read_text())
    for group, cases in suite.items():
        for case in cases:
            forms = [bytes.fromhex(m.replace("-", "")) for m in case["msgpack"]]
            shortest = min(map(len, forms))
            for form, (ok, out, _) in zip(forms, convert([("msgpack", "msgpack", f, "") for f in forms])):
                check("msgpack suite", ok and out in forms and (len(out) == shortest or out[0] in (0xCB, 0xCF, 0xD3)), f"{group} {form.hex()} -> {out}")
                want = case.get("number", case.get("string", case.get("array", case.get("map"))))
                if want is not None and "bignum" not in case:
                    ok, out, _ = convert([("msgpack", "cbor", form, "")])[0]
                    check("msgpack suite to cbor", ok and cbor2.loads(out) == want, f"{form.hex()} -> {out}")


def bson_corpus():
    options = CodecOptions(tz_aware=True, datetime_conversion=DatetimeConversion.DATETIME_MS)
    skip_text = re.compile("Bad DBRef|Dates? out of|datetime")
    for path in sorted((CORPUS / "specifications/source/bson-corpus/tests").glob("*.json")):
        suite = json.loads(path.read_text())
        for case in suite.get("valid", []):
            canonical = bytes.fromhex(case["canonical_bson"])
            forms = [canonical] + ([bytes.fromhex(case["degenerate_bson"])] if "degenerate_bson" in case else [])
            for form, (ok, out, report) in zip(forms, convert([("bson", "bson", f, "decimal128=object") for f in forms])):
                name = f"{path.stem}: {case['description']}"
                if "undefined_as_null" in report:
                    good = same_json(bson.decode(out, options), bson.decode(canonical, options))
                elif case.get("lossy"):  # NaN payloads and non-canonical decimals: the same value
                    good = ok and (out == canonical or report.get("decimals_canonicalized") == "1")
                elif path.stem in ("int64", "multi-type", "multi-type-deprecated"):  # small int64 values are narrowed
                    good = ok and same_json(bson.decode(out, options), bson.decode(canonical, options))
                else:
                    good = ok and out == canonical
                check("bson corpus", good, f"{name}: {out if not ok else out.hex()} want {canonical.hex()} {report}")
            # Canonical Extended JSON, packed by msgpack-python, must become the canonical BSON bytes.
            packed = msgpack.packb(json.loads(case["canonical_extjson"]), use_bin_type=True)
            ok, out, _ = convert([("msgpack", "bson", packed, "")])[0]
            if case.get("lossy"):
                counts["bson corpus from Extended JSON: lossy case skipped"] += 1
                continue
            check("bson corpus from Extended JSON", ok and out == canonical, f"{path.stem}: {case['description']}: {out if not ok else out.hex()} want {canonical.hex()}")
        for case in suite.get("decodeErrors", []):
            ok, out, _ = convert([("bson", "bson", bytes.fromhex(case["bson"]), "sequence=reject")])[0]
            check("bson corpus rejections", not ok, f"{path.stem}: {case['description']} accepted")
        for case in suite.get("parseErrors", []) if path.stem.startswith("decimal128") else []:
            packed = msgpack.packb({"d": {"$numberDecimal": case["string"]}})
            ok, out, _ = convert([("msgpack", "bson", packed, "")])[0]
            check("decimal128 parse errors", ok and out[4] == 3, f"{path.stem}: {case['string']} accepted as decimal128")


def same_json(a, b):
    text = lambda v: json_util.dumps(v, json_options=json_util.RELAXED_JSON_OPTIONS)
    return text(a) == text(b)


def random_tree(rng, depth=0, wide=True):
    kind = rng.randrange(13 if depth < 5 else 9) if depth else 12
    if kind == 0:
        return None
    if kind == 1:
        return rng.random() < 0.5
    if kind in (2, 3):
        bits = rng.choice([4, 7, 8, 15, 16, 31, 32, 63] + ([64] if wide else []))
        value = rng.choice([(1 << bits) - 1, 1 << (bits - 1), rng.getrandbits(bits)])
        return value if value >= 1 << 63 or rng.random() < 0.5 else -value - 1
    if kind == 4:
        return rng.choice([0.0, -0.0, 1.5, math.inf, -math.inf, math.nan, 65504.0, 5.960464477539063e-08, rng.random(), rng.uniform(-1e300, 1e300),
                           float(rng.getrandbits(20)), 3.4028234663852886e38, 5e-324])
    if kind in (5, 6):
        return "".join(chr(rng.choice([rng.randrange(1, 128), rng.randrange(0xA0, 0xD800), rng.randrange(0x10000, 0x110000)]))
                       for _ in range(rng.choice([0, 1, 5, 23, 24, 31, 32, 60, 300])))
    if kind == 7:
        return rng.randbytes(rng.choice([0, 1, 23, 24, 255, 256, 700]))
    if kind == 8:
        return dt.datetime.fromtimestamp(rng.choice([rng.randrange(0, 2**32), rng.randrange(2**32, 2**34), rng.randrange(-(2**35), 0), rng.randrange(0, 2**37)]),
                                         UTC).replace(microsecond=rng.choice([0, 500000, 1000 * rng.randrange(1000)]))
    size = rng.choice([0, 1, 3, 8, 17, 30])
    if kind in (9, 10):
        return [random_tree(rng, depth + 1, wide) for _ in range(size if depth < 3 else 2)]
    return {"".join(chr(rng.choice([rng.randrange(1, 128), rng.randrange(0xA0, 0x800)])) for _ in range(rng.randrange(0, 30))): random_tree(rng, depth + 1, wide)
            for _ in range(size if depth < 3 else 2)}


ENCODE = {
    "msgpack": lambda v, r: msgpack.packb(v, use_bin_type=True, datetime=True),
    "cbor": lambda v, r: cbor2.dumps(v, canonical=r.random() < 0.5, datetime_as_timestamp=r.random() < 0.3, timezone=UTC),
    "bson": lambda v, r: bson.encode(v),
}
DECODE = {"msgpack": unpack, "cbor": cbor2.loads, "bson": lambda d: bson.decode(d, CodecOptions(tz_aware=True, tzinfo=UTC))}


def random_trees(rounds):
    rng = random.Random(20261222)
    requests, wanted = [], []
    for _ in range(rounds):
        value = random_tree(rng, wide=False)
        while len(value) < 1:
            value = random_tree(rng, wide=False)
        wide = random_tree(rng)
        for source in ENCODE:
            for target in DECODE:
                tree = value if "bson" in (source, target) else wide
                requests.append((source, target, ENCODE[source](tree, rng), ""))
                wanted.append(tree)
    for (source, target, data, _), want, (ok, out, _) in zip(requests, wanted, convert(requests)):
        got = DECODE[target](out) if ok else out
        check(f"random {source} to {target}", ok and same(plain(got), plain(want)), f"{str(got)[:300]} want {str(want)[:300]}")
        if ok and target == "cbor" and source != "cbor":  # CBOR date texts are kept as they are
            other = cbor2.dumps(canonical_times(want), canonical=True)
            at = next((i for i, (a, b) in enumerate(zip(out, other)) if a != b), min(len(out), len(other)))
            check("deterministic cbor equals cbor2 canonical", out == other, f"at {at}: {out[max(0, at - 20):at + 12].hex()} cbor2 {other[max(0, at - 20):at + 12].hex()}")
        if ok and target == "msgpack":
            check("msgpack equals msgpack-python bytes", out == msgpack.packb(want, use_bin_type=True, datetime=True) or source == "cbor", out.hex()[:200])


def canonical_times(v):  # this writer trims trailing zeros of the fraction, cbor2 writes six digits
    if isinstance(v, dt.datetime):
        text = v.strftime("%Y-%m-%dT%H:%M:%S").rjust(19, "0") + (f".{v.microsecond:06d}".rstrip("0") if v.microsecond else "") + "Z"
        return cbor2.CBORTag(0, text)
    if isinstance(v, dict):
        return {k: canonical_times(x) for k, x in v.items()}
    if isinstance(v, list):
        return [canonical_times(x) for x in v]
    return v


def plain(v):  # normalise library-specific types and the documented CBOR mappings
    if v is cbor2.undefined:
        return None
    if isinstance(v, cbor2.CBORTag):
        return plain(v.value) if v.tag in (21, 22, 23) else ["tag", v.tag, plain(v.value)]
    if isinstance(v, bool) or v is None:
        return v
    if isinstance(v, int):
        return int(v)
    if isinstance(v, bytes):
        return bytes(v)
    if isinstance(v, dict) or type(v).__name__ == "frozendict":
        return {k: plain(x) for k, x in v.items()}
    if isinstance(v, (list, tuple)):
        return [plain(x) for x in v]
    return v


def cbor_wg():
    root = CORPUS / "cbor-test-vectors/tests"
    for name in ("rfc8949/bad.cbor", "spike/spike.cbor"):
        cases = [t for t in cbor2.loads((root / name).read_bytes())["tests"] if isinstance(t.get("encoded"), bytes)]
        results = convert([("cbor", "cbor", t["encoded"], "bignums=tag") for t in cases])
        for t, (ok, out, report) in zip(cases, results):
            if "bad" in name:
                check("cbor-wg malformed rejected", not ok or "tags_with_unexpected_content" in report, f"{t.get('description')} {t['encoded'].hex()[:60]} accepted")
            else:
                want = cbor2.loads(t["encoded"])
                check("cbor-wg spike", ok and same(plain(cbor2.loads(out)), plain(want)), f"{t.get('description')} {t['encoded'].hex()[:80]} -> {out if not ok else out.hex()[:80]}")


def files():
    suffixes = {".bson": "bson", ".cbor": "cbor", ".dag-cbor": "cbor", ".mp": "msgpack", ".msgpack": "msgpack", ".mpk": "msgpack"}
    options = CodecOptions(tz_aware=True, datetime_conversion=DatetimeConversion.DATETIME_MS)
    for path in sorted(CORPUS.rglob("*")):
        kind = suffixes.get(path.suffix)
        if not kind or not path.is_file() or path.is_symlink() or not 0 < path.stat().st_size < 8 << 20 or ".git" in path.parts:
            continue
        data = path.read_bytes()
        name = str(path.relative_to(CORPUS))
        try:
            if kind == "bson":
                want = bson.decode_all(data, options)
            elif kind == "cbor":
                want = cbor2.loads(data)
            else:
                unpacker = msgpack.Unpacker(raw=False, strict_map_key=False, timestamp=0)
                unpacker.feed(data)
                want = list(unpacker)
                if unpacker.tell() != len(data):
                    raise ValueError("trailing bytes")
        except Exception as error:  # the library refuses the file
            want = error
        extra = {"bson": "sequence=array decimal128=object top_level=sequence", "cbor": "bignums=tag", "msgpack": "sequence=array"}[kind]
        ok, out, report = convert([(kind, kind, data, extra)])[0]
        if isinstance(want, Exception):
            counts[f"files {kind}: library refuses, converter " + ("reads" if ok else "refuses")] += 1
            print(f"  {name}: library {type(want).__name__}: {str(want)[:80]} / converter {'reads' if ok else out}")
            continue
        if not ok:
            counts[f"files {kind}: typed rejection of a file the library reads"] += 1
            print(f"  {name}: library reads / converter {out}")
            continue
        if kind == "bson":
            good = same_json(bson.decode_all(out, options), want) if "undefined_as_null" not in report else True
        elif kind == "cbor":
            got = cbor2.loads(out)
            good = out == data or "keys_stringified" in report or same(plain(got), plain(want))
            counts["files cbor byte-identical"] += out == data
        else:
            good = "keys_stringified" in report or repr(msgpack.unpackb(out, raw=False, strict_map_key=False, timestamp=0)) == repr(want)
        check(f"files {kind}", good, f"{name} differs {report}")


cbor_vectors()
msgpack_suite()
bson_corpus()
random_trees(int(sys.argv[3]) if len(sys.argv) > 3 else 1500)
cbor_wg()
files()
for name, count in sorted(counts.items()):
    print(f"{count:7} {name}")
print(f"{len(problems)} problems")
for line in problems[:40]:
    print("  " + line[:700])
sys.exit(bool(problems))
