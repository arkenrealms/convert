#!/usr/bin/env python3
"""Differential proof of arken_fmt_json_v1 against Python's json module, the json5 reference
implementation and VS Code's jsonc-parser. Manual tool: nothing here runs in CTest.

  python3 -I oracle.py TEST_EXECUTABLE CORPUS_DIRECTORY [NODE_DIRECTORY]

CORPUS_DIRECTORY holds shallow clones of nst/JSONTestSuite, json5/json5-tests,
simdjson/simdjson-data, miloyip/nativejson-benchmark and tsconfig/bases. NODE_DIRECTORY is where
`npm install json5 jsonc-parser` ran; without it the JSON5 and JSONC comparisons are skipped.
"""
import base64, json, math, pathlib, random, re, subprocess, sys

EXE, CORPUS = sys.argv[1], pathlib.Path(sys.argv[2])
NODE = sys.argv[3] if len(sys.argv) > 3 else None
RELAXED = "duplicate_keys=last,lone_surrogates=replace"
PLAIN = RELAXED + ",indent=0"
problems = []


def batch(jobs):
    """[(from, to, options, bytes)] -> [(code, bytes)]"""
    blob = b"".join(f"{a} {b} {o or '-'} {len(s)}\n".encode() + s for a, b, o, s in jobs)
    out = subprocess.run([EXE, "--batch"], input=blob, stdout=subprocess.PIPE, check=True).stdout
    results, at = [], 0
    while at < len(out):
        end = out.index(b"\n", at)
        code, size = out[at:end].split()
        at = end + 1 + int(size)
        results.append((code.decode(), out[end + 1:at]))
    assert len(results) == len(jobs)
    return results


def accepts(data):
    try:
        python_parse(data)
        return True
    except ValueError:
        return False


def reject_constant(name):
    raise ValueError(name)


def python_parse(data):
    """Strict Python parse of UTF-8 bytes (an initial BOM is dropped). Raises when it rejects."""
    text = data.decode("utf-16" if data[:2] in (b"\xff\xfe", b"\xfe\xff") else "utf-8")
    return json.loads(text.removeprefix("\ufeff"), parse_constant=reject_constant)


def scrub(value):
    """The documented policy differences: lone surrogates, 64-bit integers, negative zero."""
    if isinstance(value, str):
        return re.sub("[\ud800-\udfff]", "\ufffd", value)
    if isinstance(value, list):
        return [scrub(v) for v in value]
    if isinstance(value, dict):
        return {scrub(k): scrub(v) for k, v in value.items()}
    if isinstance(value, int) and not isinstance(value, bool) and not -2**63 <= value < 2**64:
        return float(value) if abs(value) < 2**1024 - 2**970 else math.inf
    return value


def finite(value):
    if isinstance(value, float):
        return math.isfinite(value)
    if isinstance(value, list):
        return all(map(finite, value))
    return not isinstance(value, dict) or all(map(finite, value.values()))


def depth(value):
    if isinstance(value, list):
        return 1 + max(map(depth, value), default=0)
    if isinstance(value, dict):
        return 1 + max(map(depth, value.values()), default=0)
    return 0


def same(a, b):
    if isinstance(a, float) and isinstance(b, float):
        return a == b and math.copysign(1, a) == math.copysign(1, b)
    if a == 0 and b == 0 and type(a) is int and type(b) is float:
        return True  # -0 is an int in Python and a real here
    if type(a) is not type(b):
        return False
    if isinstance(a, list):
        return len(a) == len(b) and all(map(same, a, b))
    if isinstance(a, dict):
        return list(a) == list(b) and all(same(a[k], b[k]) for k in a)
    return a == b


def compare_json(name, data, result, preserved):
    """One document: normalised result and literal-preserving result against Python."""
    code, out = result
    try:
        expected = python_parse(data)
    except (ValueError, RecursionError):
        if code == "ok" or preserved[0] == "ok":
            problems.append(f"{name}: accepted what Python rejects: {data[:80]!r}")
        return "rejected"
    if depth(expected) > 256:
        if code != "depth_limit":
            problems.append(f"{name}: {code} instead of depth_limit")
        return "depth"
    clean = scrub(expected)
    if not finite(clean):
        if code != "number_range":
            problems.append(f"{name}: {code} instead of number_range")
    elif code != "ok":
        problems.append(f"{name}: rejected ({code} {out.decode()}): {data[:80]!r}")
        return "rejected"
    elif not same(clean, json.loads(out)):
        problems.append(f"{name}: value differs: {data[:80]!r} {out[:80]!r}")
    # Literal-preserving output parses to the very same Python value, big integers included.
    if preserved[0] != "ok" or repr(json.loads(preserved[1])) != repr(scrub_text(expected)):
        problems.append(f"{name}: literal route differs: {data[:80]!r} {preserved[1][:80]!r}")
    return "equal" if finite(clean) else "range"


def scrub_text(value):
    if isinstance(value, str):
        return re.sub("[\ud800-\udfff]", "\ufffd", value)
    if isinstance(value, list):
        return [scrub_text(v) for v in value]
    if isinstance(value, dict):
        return {scrub_text(k): scrub_text(v) for k, v in value.items()}
    return value


def run_json(names, documents):
    jobs = []
    for data in documents:
        jobs += [("json", "json", PLAIN + ",numbers=normalize", data), ("json", "json", PLAIN, data)]
    results = batch(jobs)
    tally = {}
    for i, (name, data) in enumerate(zip(names, documents)):
        verdict = compare_json(name, data, results[2 * i], results[2 * i + 1])
        tally[verdict] = tally.get(verdict, 0) + 1
    return tally


def test_suite():
    files = sorted((CORPUS / "JSONTestSuite/test_parsing").glob("*.json"))
    data = [f.read_bytes() for f in files]
    relaxed = batch([("json", "json", PLAIN + ",numbers=normalize", d) for d in data])
    default = batch([("json", "json", "", d) for d in data])
    data_route = batch([("json", "json5", "", d) for d in data])  # decoder -> data model -> encoder
    counts = {"y": 0, "n": 0, "i": 0}
    for f, d, r, s, m in zip(files, data, relaxed, default, data_route):
        kind = f.name[0]
        counts[kind] += 1
        if kind == "y":
            if r[0] != "ok" or not same(scrub(python_parse(d)), json.loads(r[1])):
                problems.append(f"{f.name}: must be accepted, got {r}")
            if s[0] != "ok" or m[0] != "ok":
                print(f"  y_ rejected by default options: {f.name}: {s[0]} / {m[0]}")
        elif kind == "n":
            if any(x[0] == "ok" for x in (r, s, m)) or (len(d) and s[0] == "internal_failure"):
                problems.append(f"{f.name}: must be rejected")
        else:
            print(f"  {f.name}: default {m[0]}, relaxed {r[0]}")
    print("JSONTestSuite test_parsing", counts)
    files = sorted((CORPUS / "JSONTestSuite/test_transform").glob("*.json"))
    for f, r in zip(files, batch([("json", "json", "indent=0,numbers=normalize", f.read_bytes()) for f in files])):
        print(f"  transform {f.name}: {r[0]} {r[1][:60]!r}")


def json5_suite():
    accepted = rejected = 0
    for f in sorted((CORPUS / "json5-tests").rglob("*")):
        if f.suffix not in (".json", ".json5", ".js", ".txt"):
            continue
        d = f.read_bytes()
        (as5, _), (asc, _) = batch([("json5", "json5", RELAXED, d), ("json", "json5", RELAXED, d)])
        # .json and .json5 are valid JSON5; .js (ES5) and .txt are not. Python says what is JSON:
        # irregular-block-comment.json, in spite of its name, is not.
        want5, want = f.suffix in (".json", ".json5"), accepts(d)
        accepted += want5
        rejected += not want5
        if (as5 == "ok") != want5 or (asc == "ok") != want:
            problems.append(f"json5-tests {f.name}: json5 {as5}, json {asc}")
    print(f"json5-tests: {accepted} to accept, {rejected} to reject")


def real_files():
    names, documents = [], []
    for root in ("simdjson-data", "nativejson-benchmark", "bases"):
        for f in sorted((CORPUS / root).rglob("*.json")):
            if ".git" not in f.parts and f.stat().st_size <= 64 * 1024 * 1024:
                names.append(str(f.relative_to(CORPUS)))
                documents.append(f.read_bytes())
    print("real .json files", len(names), sum(map(len, documents)), "bytes", run_json(names, documents))
    for f in sorted(CORPUS.rglob("*.ndjson")):
        d = f.read_bytes()
        try:
            expected = [python_parse(line) for line in d.split(b"\n") if line.strip()]
        except ValueError:
            expected = None
        code, out = batch([("ndjson", "json", PLAIN, d)])[0]
        back = batch([("ndjson", "ndjson", RELAXED, d)])[0]
        if (code == "ok") != (expected is not None):
            problems.append(f"{f.name}: {code} {out[:100]}")
        elif expected is not None:
            lines = [json.loads(x) for x in back[1].splitlines()]
            if not same(scrub(expected), json.loads(out)) or not same(scrub(expected), lines):
                problems.append(f"{f.name}: records differ")
        print(f"  {f.name}: {code}, {len(expected) if expected is not None else 'invalid'} records")


def random_value(rng, level=0):
    pick = rng.randrange(9 if level < 5 else 6)
    if pick == 0:
        return rng.choice([None, True, False])
    if pick == 1:
        return rng.choice([rng.randrange(-100, 100), rng.randrange(-2**63, 2**64), rng.randrange(-2**80, 2**80)])
    if pick in (2, 3):
        return rng.choice([rng.random(), rng.uniform(-1e6, 1e6), rng.random() * 10.0 ** rng.randrange(-320, 308)])
    if pick in (4, 5):
        return "".join(chr(rng.choice([rng.randrange(128), rng.randrange(0xd800), rng.randrange(0xe000, 0x110000)])) for _ in range(rng.randrange(20)))
    if pick in (6, 7):
        return [random_value(rng, level + 1) for _ in range(rng.randrange(6))]
    return {str(random_value(rng, 9)) if rng.random() < .1 else f"k{i}": random_value(rng, level + 1) for i in range(rng.randrange(6))}


ALPHABET = b'[]{}:,"\'\\/*0123456789eE+-.xunaftrlINy \n\r\t\xc3\xa9\xe2\x80\xa8'


def mutate(rng, data):
    data = bytearray(data)
    for _ in range(rng.randrange(1, 3)):
        at = rng.randrange(len(data) + 1)
        action = rng.randrange(3)
        if action == 0:
            data.insert(at, rng.choice(ALPHABET))
        elif at < len(data):
            if action == 1:
                del data[at]
            else:
                data[at] = rng.choice(ALPHABET)
    return bytes(data)


def generated():
    rng = random.Random(8259)
    documents = []
    while len(documents) < 20000:
        value = random_value(rng)
        text = json.dumps(value, ensure_ascii=rng.random() < .5, indent=rng.choice([None, 1, "\t"])).encode()
        documents += [text] + [mutate(rng, text) for _ in range(4)]
    # Short documents reach deeper into the grammar.
    seeds = [b"-0", b"1.5e+3", b"[1,2]", b'{"a":1}', b'"\\u00e9\\ud83d\\ude00"', b"true", b'"\\n"', b"[[],{}]", b"0.1", b"1E400", b"123456789012345678901"]
    documents += [mutate(rng, rng.choice(seeds)) for _ in range(100000)]
    print("generated JSON", len(documents), run_json([f"generated {i}" for i in range(len(documents))], documents))
    # The writer's formatting is Python's formatting.
    values = [v for v in (random_value(rng) for _ in range(5000)) if not re.search(r"\d\.\d|\de", json.dumps(v)) and scrub(v) == v]
    for indent in (1, 2, 8):
        for ascii_only in (True, False):
            for sort in (True, False):
                jobs = [("json", "json", f"indent={indent},ascii_only={str(ascii_only).lower()},sort_keys={str(sort).lower()}", json.dumps(v).encode()) for v in values]
                for v, r in zip(values, batch(jobs)):
                    text = json.dumps(v, indent=indent, ensure_ascii=ascii_only, sort_keys=sort) + "\n"
                    if r[1] != text.encode() and not (ascii_only and "\x7f" in text):
                        problems.append(f"formatting differs: {text[:80]!r} {r}")
    print("formatting compared", len(values) * 12)


SCRIPT = r"""
const JSON5 = require('json5'), jsonc = require('jsonc-parser');
const tag = v => typeof v === 'number' ? (Object.is(v, -0) ? '#-0' : Number.isFinite(v) ? '#' + v : '#' + String(v))
  : typeof v === 'string' ? '$' + v.toWellFormed() : Array.isArray(v) ? v.map(tag)
  : v && typeof v === 'object' ? {o: Object.keys(v).map(k => [k.toWellFormed(), tag(v[k])])} : v;
const jobs = JSON.parse(require('fs').readFileSync(0, 'utf8'));
console.log(JSON.stringify(jobs.map(([kind, data]) => {
  const text = Buffer.from(data, 'base64').toString('utf8');
  try {
    if (kind === 'json5') return [tag(JSON5.parse(text))];
    const errors = [], value = jsonc.parse(text, errors, {allowTrailingComma: true, disallowComments: false});
    return errors.length ? null : [tag(value)];
  } catch (e) { return null; }
})));
"""


def relaxed_dialects():
    rng = random.Random(5)
    seeds5 = [f.read_bytes() for f in sorted((CORPUS / "json5-tests").rglob("*.json5")) if f.stat().st_size < 400]
    seeds5 += [b"{a:1,'b':0xFF,}", b"[.5,5.,+1,-Infinity,NaN,]", "{\u00e9:'\\x41\\\n\\v\\0'}".encode(), b"/*a*/[1]//b", b"-0x1f", b"'\\u0041'", b"{\\u0061b:1}", b"5.e3"]
    seedsc = [b'{"a":1,/*c*/"b":[1,2,],}', b"//x\n[1]", b"[1/**/,]", b'"/*"', b'{"a"://\n1}']
    configs = [f.read_bytes() for f in sorted((CORPUS / "bases").rglob("*.json")) if ".git" not in f.parts]
    print("tsconfig files read as jsonc", len(configs))
    jobs = [("jsonc", s) for s in configs] + [("json5", s) for s in configs] + [("json5", s) for s in seeds5] + [("jsonc", s) for s in seedsc]
    jobs += [("json5", mutate(rng, rng.choice(seeds5))) for _ in range(60000)]
    jobs += [("jsonc", mutate(rng, rng.choice(seedsc))) for _ in range(30000)]
    jobs = [(k, d) for k, d in jobs if valid_utf8(d)]
    payload = json.dumps([[k, base64.b64encode(d).decode()] for k, d in jobs])
    expected = json.loads(subprocess.run(["node", "-e", SCRIPT], cwd=NODE, input=payload.encode(), stdout=subprocess.PIPE, check=True).stdout)
    # The result is read back by the json5 reference too, so both sides use one number model.
    ours = batch([(k, "json5", PLAIN, d) for k, d in jobs])
    payload = json.dumps([["json5", base64.b64encode(o).decode()] for _, o in ours])
    actual = json.loads(subprocess.run(["node", "-e", SCRIPT], cwd=NODE, input=payload.encode(), stdout=subprocess.PIPE, check=True).stdout)
    tally = {}
    for (kind, data), want, (code, out), got in zip(jobs, expected, ours, actual):
        if want is None:
            verdict = "both reject" if code != "ok" else "only ours accepts"
        elif code != "ok":
            verdict = f"only ours rejects ({code})"
        else:
            verdict = "equal" if want == got else "different"
        tally[kind, verdict] = tally.get((kind, verdict), 0) + 1
        if verdict not in ("both reject", "equal") and tally[kind, verdict] <= 12:
            print("  ", kind, verdict, data[:100], out[:100])
    for key in sorted(tally):
        print(" ", *key, tally[key])


def valid_utf8(data):
    try:
        data.decode()
        return True
    except ValueError:
        return False


sys.setrecursionlimit(20000)
test_suite()
json5_suite()
real_files()
generated()
if NODE:
    relaxed_dialects()
print("PROBLEMS" if problems else "no unexplained differences", len(problems))
for p in problems[:40]:
    print(" ", p)
sys.exit(bool(problems))
